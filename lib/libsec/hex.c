/*
 * hex.c: bytes as hex digits and back (Plan 9's enc16 and dec16), for
 * keys in text files and Tinderbox's rpc.
 */
#include <u.h>
#include <libc.h>
#include "sec.h"

int
enc16(char *out, int max, uchar *in, int n)
{
	static char digit[] = "0123456789abcdef";
	int i;

	if(max < 2*n+1)
		return -1;
	for(i = 0; i < n; i++){
		out[2*i] = digit[in[i]>>4];
		out[2*i+1] = digit[in[i]&0xF];
	}
	out[2*n] = 0;
	return 2*n;
}

static int
hexval(int c)
{
	if(c >= '0' && c <= '9')
		return c - '0';
	if(c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if(c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

int
dec16(uchar *out, int max, char *in, int n)
{
	int i, hi, lo;

	if(n%2 != 0 || n/2 > max)
		return -1;
	for(i = 0; i < n/2; i++){
		hi = hexval(in[2*i]);
		lo = hexval(in[2*i+1]);
		if(hi < 0 || lo < 0)
			return -1;
		out[i] = hi<<4 | lo;
	}
	return n/2;
}
