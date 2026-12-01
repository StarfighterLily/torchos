#include <u.h>
#include <libc.h>
#include "usb.h"

/*
 * NCM's transfer blocks (Universal Serial Bus Communications Class
 * Subclass Specification for Network Control Model Devices 1.0, 3): a
 * header, and tables saying where in the block its frames are. The 16-bit
 * form, which every device has.
 */

enum {
	Nth	= 0x484d434e,	/* NCMH */
	Ndp	= 0x304d434e,	/* NCM0: without check sequences */
	Ndpcrc	= 0x314d434e,	/* NCM1: each frame has its CRC after it */
	Nthlen	= 12,
	Ndplen	= 8,
	Maxndp	= 32,		/* tables in a block */
};

static u32
get2(const uchar *p)
{
	return p[0] | p[1]<<8;
}

static u32
get4(const uchar *p)
{
	return p[0] | p[1]<<8 | p[2]<<16 | (u32)p[3]<<24;
}

static void
put(uchar *p, int n, u32 v)
{
	while(n-- > 0){
		*p++ = v;
		v >>= 8;
	}
}

/* fn is called with each frame in the block: how many, or -1 if it makes no sense (after those before it) */
int
ncmunpack(const uchar *b, int n, void (*fn)(void*, const uchar*, int), void *arg)
{
	u32 ndp, len, off, flen, i, crc;
	int nf, t;

	if(n < Nthlen || get4(b) != Nth || get2(b+4) != Nthlen)
		return -1;
	if(get2(b+8) != 0 && get2(b+8) < (u32)n)
		n = get2(b+8);
	nf = 0;
	t = 0;
	for(ndp = get2(b+10); ndp != 0; ndp = get2(b+ndp+6)){
		if(t++ == Maxndp || ndp + Ndplen + 4 > (u32)n || (get4(b+ndp) != Ndp && get4(b+ndp) != Ndpcrc))
			return -1;
		crc = get4(b+ndp) == Ndpcrc ? 4 : 0;
		len = get2(b+ndp+4);
		if(len < Ndplen + 4 || ndp + len > (u32)n)
			return -1;
		for(i = Ndplen; i + 4 <= len; i += 4){
			off = get2(b+ndp+i);
			flen = get2(b+ndp+i+2);
			if(off == 0 || flen == 0)
				break;
			if(off + flen > (u32)n || flen < crc)
				return -1;
			fn(arg, b + off, flen - crc);
			nf++;
		}
	}
	return nf;
}

/* a block of one frame of n bytes, in to, which has Ncmhdr bytes more than that: how long. Its place is as the device asks: off%divisor is rem */
int
ncmpack(uchar *to, int seq, const uchar *frame, int n, int divisor, int rem)
{
	int off;

	off = Nthlen + Ndplen + 8;
	if(divisor > 0)
		while(off % divisor != rem % divisor)
			off++;
	memset(to, 0, off);
	put(to, 4, Nth);
	put(to+4, 2, Nthlen);
	put(to+6, 2, seq);
	put(to+8, 2, off + n);
	put(to+10, 2, Nthlen);
	put(to+Nthlen, 4, Ndp);
	put(to+Nthlen+4, 2, Ndplen + 8);
	put(to+Nthlen+Ndplen, 2, off);
	put(to+Nthlen+Ndplen+2, 2, n);
	memmove(to + off, frame, n);
	return off + n;
}
