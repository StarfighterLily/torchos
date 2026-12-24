/*
 * rt.c: libgcc's bit counts, which cproc's code calls for GCC's
 * __builtin_clz, ctz, popcount and ffs (design.md D18): QBE has no
 * instruction for them, and the kernel (uACPI's stdlib.c with it) uses
 * them. clang's kernel never calls these, but has them, as one source
 * makes both. The si2 ones take 32 bits, the di2 ones 64; a count of
 * leading or trailing zeros in no bits at all is the width.
 */

#include "u.h"

int
__clzdi2(u64 x)
{
	int n;

	if(x == 0)
		return 64;
	n = 0;
	if((x >> 32) == 0){ n += 32; x <<= 32; }
	if((x >> 48) == 0){ n += 16; x <<= 16; }
	if((x >> 56) == 0){ n += 8; x <<= 8; }
	if((x >> 60) == 0){ n += 4; x <<= 4; }
	if((x >> 62) == 0){ n += 2; x <<= 2; }
	if((x >> 63) == 0)
		n++;
	return n;
}

int
__clzsi2(u32 x)
{
	return __clzdi2(x) - 32;
}

int
__ctzdi2(u64 x)
{
	int n;

	if(x == 0)
		return 64;
	n = 0;
	if((x & 0xffffffff) == 0){ n += 32; x >>= 32; }
	if((x & 0xffff) == 0){ n += 16; x >>= 16; }
	if((x & 0xff) == 0){ n += 8; x >>= 8; }
	if((x & 0xf) == 0){ n += 4; x >>= 4; }
	if((x & 0x3) == 0){ n += 2; x >>= 2; }
	if((x & 0x1) == 0)
		n++;
	return n;
}

int
__ctzsi2(u32 x)
{
	if(x == 0)
		return 32;
	return __ctzdi2(x);
}

int
__popcountdi2(u64 x)
{
	x = x - (x >> 1 & 0x5555555555555555ULL);
	x = (x & 0x3333333333333333ULL) + (x >> 2 & 0x3333333333333333ULL);
	x = (x + (x >> 4)) & 0x0f0f0f0f0f0f0f0fULL;
	return (x * 0x0101010101010101ULL) >> 56;
}

int
__popcountsi2(u32 x)
{
	return __popcountdi2(x);
}

/* one more than the index of the lowest bit set; 0 if none is */
int
__ffsdi2(vlong x)
{
	if(x == 0)
		return 0;
	return __ctzdi2(x) + 1;
}

int
__ffssi2(int x)
{
	return __ffsdi2((u32)x);
}
