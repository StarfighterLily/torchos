/*
 * flatetest.c: libflate for tools/hosttest.py, which has the answers from
 * Python's zlib. Requests on standard input, each 'd' (deflate), 'i'
 * (inflate) or 'c' (the CRC), a byte of level, four of length and the
 * data; an answer to each on standard output, a byte (0, or 1 for an
 * error), four of length and the data (an error's words; inflate's is
 * followed by four more bytes, how many it read). Deflating reads and
 * writes in odd-sized pieces; inflating gives up at Maxout bytes.
 */
#include <u.h>
#include <libc.h>
#include "flate.h"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

enum {
	Maxout	= 64<<20,
};

static uchar *in, *out;
static u32 nin, pin, nout, aout;

static int
get(void *v)
{
	USED(v);
	return pin < nin ? in[pin++] : -1;
}

static int
rd(void *v, void *buf, int n)
{
	USED(v);
	if(n > 7777)
		n = 7777;
	if((u32)n > nin - pin)
		n = nin - pin;
	memcpy(buf, in + pin, n);
	pin += n;
	return n;
}

static int
wr(void *v, void *buf, int n)
{
	USED(v);
	if(nout + n > Maxout)
		return -1;
	if(nout + n > aout){
		aout = 2*(nout + n);
		out = realloc(out, aout);
	}
	memcpy(out + nout, buf, n);
	nout += n;
	return n;
}

static void
put32(u32 v)
{
	uchar b[4] = { v, v>>8, v>>16, v>>24 };

	fwrite(b, 1, 4, stdout);
}

int
main(void)
{
	uchar h[6];
	char err[ERRMAX];
	u32 crc;
	int rv;

#ifdef _WIN32
	_setmode(0, _O_BINARY);
	_setmode(1, _O_BINARY);
#endif
	while(fread(h, 1, 6, stdin) == 6){
		nin = h[2] | h[3]<<8 | h[4]<<16 | (u32)h[5]<<24;
		in = malloc(nin + (nin == 0));
		if(fread(in, 1, nin, stdin) != nin)
			return 2;
		pin = nout = 0;
		rv = 0;
		if(h[0] == 'd')
			rv = deflate(nil, wr, h[1], nil, rd);
		else if(h[0] == 'i')
			rv = inflate(nil, wr, nil, get);
		else{
			/* in two pieces */
			crc = crc32(crc32(0, in, nin/3), in + nin/3, nin - nin/3);
			wr(nil, &crc, 4);
		}
		if(rv < 0){
			err[0] = 0;
			errstr(err, sizeof err);
			nout = 0;
			wr(nil, err, strlen(err));
		}
		putchar(rv < 0);
		put32(nout);
		fwrite(out, 1, nout, stdout);
		if(h[0] == 'i')
			put32(pin);
		free(in);
	}
	free(out);
	return 0;
}
