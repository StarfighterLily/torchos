/*
 * zsize.c: how small classic zlib (third_party/zlib) deflates, the
 * yardstick tools/flatecheck.py holds libflate's deflate to. Python's own
 * zlib can't be: on Windows it is zlib-ng now, whose levels 4 to 6 match
 * differently. Requests on standard input, each a byte of level, four of
 * length and the data; an answer to each on standard output, four bytes:
 * the size of the raw deflate stream (no zlib header, as libflate's),
 * made with a 32K window and zlib's default memory level and strategy.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zlib.h"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

static void
put32(unsigned long v)
{
	unsigned char b[4] = { v, v>>8, v>>16, v>>24 };

	fwrite(b, 1, 4, stdout);
}

static long
size(int level, unsigned char *in, unsigned long nin)
{
	z_stream z;
	unsigned char buf[16384];
	long n;
	int rv;

	memset(&z, 0, sizeof z);
	if(deflateInit2(&z, level, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
		return -1;
	z.next_in = in;
	z.avail_in = nin;
	n = 0;
	do{
		z.next_out = buf;
		z.avail_out = sizeof buf;
		rv = deflate(&z, Z_FINISH);
		n += sizeof buf - z.avail_out;
	}while(rv == Z_OK);
	deflateEnd(&z);
	return rv == Z_STREAM_END ? n : -1;
}

int
main(void)
{
	unsigned char h[5], *in;
	unsigned long nin;
	long n;

#ifdef _WIN32
	_setmode(0, _O_BINARY);
	_setmode(1, _O_BINARY);
#endif
	while(fread(h, 1, 5, stdin) == 5){
		nin = h[1] | h[2]<<8 | h[3]<<16 | (unsigned long)h[4]<<24;
		in = malloc(nin + (nin == 0));
		if(in == NULL || fread(in, 1, nin, stdin) != nin)
			return 2;
		n = size(h[0], in, nin);
		free(in);
		if(n < 0){
			fprintf(stderr, "zsize: deflate failed at level %d\n", h[0]);
			return 1;
		}
		put32(n);
	}
	return 0;
}
