/*
 * xxh3.c: XXH3's 64-bit hash with its default secret and no seed, as
 * LLVM's xxh3_64bits computes it (llvm/lib/Support/xxhash.cpp, from Yann
 * Collet's xxHash, BSD-2-Clause): lld hashes each piece of a mergeable
 * section with it, and the hash's top bits choose where the piece goes,
 * so the output's order depends on it bit for bit. The 128-bit products
 * are made of 32-bit ones, as xxHash does where there's no __int128.
 */

#include "ld.h"

enum {
	Stripe	= 64,
	Consume	= 8,
	Midmax	= 240,
	Secretmin = 136,
};

static const u32 P32_1 = 0x9E3779B1U;
static const u32 P32_2 = 0x85EBCA77U;
static const u32 P32_3 = 0xC2B2AE3DU;
static const u64 P64_1 = 0x9E3779B185EBCA87ULL;
static const u64 P64_2 = 0xC2B2AE3D27D4EB4FULL;
static const u64 P64_3 = 0x165667B19E3779F9ULL;
static const u64 P64_4 = 0x85EBCA77C2B2AE63ULL;
static const u64 P64_5 = 0x27D4EB2F165667C5ULL;
static const u64 PMX1 = 0x165667919E3779F9ULL;
static const u64 PMX2 = 0x9FB21C651E98DF25ULL;

/* pseudorandom bytes from FARSH, xxHash's kSecret */
static uchar secret[192] = {
	0xb8, 0xfe, 0x6c, 0x39, 0x23, 0xa4, 0x4b, 0xbe, 0x7c, 0x01, 0x81, 0x2c, 0xf7, 0x21, 0xad, 0x1c,
	0xde, 0xd4, 0x6d, 0xe9, 0x83, 0x90, 0x97, 0xdb, 0x72, 0x40, 0xa4, 0xa4, 0xb7, 0xb3, 0x67, 0x1f,
	0xcb, 0x79, 0xe6, 0x4e, 0xcc, 0xc0, 0xe5, 0x78, 0x82, 0x5a, 0xd0, 0x7d, 0xcc, 0xff, 0x72, 0x21,
	0xb8, 0x08, 0x46, 0x74, 0xf7, 0x43, 0x24, 0x8e, 0xe0, 0x35, 0x90, 0xe6, 0x81, 0x3a, 0x26, 0x4c,
	0x3c, 0x28, 0x52, 0xbb, 0x91, 0xc3, 0x00, 0xcb, 0x88, 0xd0, 0x65, 0x8b, 0x1b, 0x53, 0x2e, 0xa3,
	0x71, 0x64, 0x48, 0x97, 0xa2, 0x0d, 0xf9, 0x4e, 0x38, 0x19, 0xef, 0x46, 0xa9, 0xde, 0xac, 0xd8,
	0xa8, 0xfa, 0x76, 0x3f, 0xe3, 0x9c, 0x34, 0x3f, 0xf9, 0xdc, 0xbb, 0xc7, 0xc7, 0x0b, 0x4f, 0x1d,
	0x8a, 0x51, 0xe0, 0x4b, 0xcd, 0xb4, 0x59, 0x31, 0xc8, 0x9f, 0x7e, 0xc9, 0xd9, 0x78, 0x73, 0x64,
	0xea, 0xc5, 0xac, 0x83, 0x34, 0xd3, 0xeb, 0xc3, 0xc5, 0x81, 0xa0, 0xff, 0xfa, 0x13, 0x63, 0xeb,
	0x17, 0x0d, 0xdd, 0x51, 0xb7, 0xf0, 0xda, 0x49, 0xd3, 0x16, 0x55, 0x26, 0x29, 0xd4, 0x68, 0x9e,
	0x2b, 0x16, 0xbe, 0x58, 0x7d, 0x47, 0xa1, 0xfc, 0x8f, 0xf8, 0xb8, 0xd1, 0x7a, 0xd0, 0x31, 0xce,
	0x45, 0xcb, 0x3a, 0x8f, 0x95, 0x16, 0x04, 0x28, 0xaf, 0xd7, 0xfb, 0xca, 0xbb, 0x4b, 0x40, 0x7e,
};

static u64
rotl(u64 x, int r)
{
	return x << r | x >> (64 - r);
}

static u32
swap32(u32 x)
{
	return x >> 24 | (x >> 8 & 0xff00) | (x << 8 & 0xff0000) | x << 24;
}

static u64
swap64(u64 x)
{
	return (u64)swap32(x) << 32 | swap32(x >> 32);
}

/* the 128-bit product's halves, xored */
static u64
mulfold(u64 a, u64 b)
{
	u64 ll, hl, lh, hh, cross, upper, lower;

	ll = (a & 0xffffffff) * (b & 0xffffffff);
	hl = (a >> 32) * (b & 0xffffffff);
	lh = (a & 0xffffffff) * (b >> 32);
	hh = (a >> 32) * (b >> 32);
	cross = (ll >> 32) + (hl & 0xffffffff) + lh;
	upper = (hl >> 32) + (cross >> 32) + hh;
	lower = cross << 32 | (ll & 0xffffffff);
	return upper ^ lower;
}

static u64
avalanche64(u64 h)
{
	h ^= h >> 33;
	h *= P64_2;
	h ^= h >> 29;
	h *= P64_3;
	h ^= h >> 32;
	return h;
}

static u64
avalanche(u64 h)
{
	h ^= h >> 37;
	h *= PMX1;
	h ^= h >> 32;
	return h;
}

static u64
len1to3(uchar *in, usize len)
{
	u32 c;

	c = (u32)in[0] << 16 | (u32)in[len >> 1] << 24 | in[len-1] | (u32)len << 8;
	return avalanche64((u64)c ^ (u64)(get32(secret) ^ get32(secret+4)));
}

static u64
len4to8(uchar *in, usize len)
{
	u64 acc;

	acc = get64(secret+8) ^ get64(secret+16);
	acc ^= (u64)get32(in+len-4) | (u64)get32(in) << 32;
	acc ^= rotl(acc, 49) ^ rotl(acc, 24);
	acc *= PMX2;
	acc ^= (acc >> 35) + len;
	acc *= PMX2;
	return acc ^ (acc >> 28);
}

static u64
len9to16(uchar *in, usize len)
{
	u64 lo, hi;

	lo = (get64(secret+24) ^ get64(secret+32)) ^ get64(in);
	hi = (get64(secret+40) ^ get64(secret+48)) ^ get64(in+len-8);
	return avalanche(len + swap64(lo) + hi + mulfold(lo, hi));
}

static u64
mix16(uchar *in, uchar *s)
{
	return mulfold(get64(in) ^ get64(s), get64(in+8) ^ get64(s+8));
}

static u64
len17to128(uchar *in, usize len)
{
	u64 acc, e;

	acc = len * P64_1;
	acc += mix16(in, secret);
	e = mix16(in+len-16, secret+16);
	if(len > 32){
		acc += mix16(in+16, secret+32);
		e += mix16(in+len-32, secret+48);
		if(len > 64){
			acc += mix16(in+32, secret+64);
			e += mix16(in+len-48, secret+80);
			if(len > 96){
				acc += mix16(in+48, secret+96);
				e += mix16(in+len-64, secret+112);
			}
		}
	}
	return avalanche(acc + e);
}

static u64
len129to240(uchar *in, usize len)
{
	u64 acc;
	usize i, n;

	acc = len * P64_1;
	n = len / 16;
	for(i = 0; i < 8; i++)
		acc += mix16(in + 16*i, secret + 16*i);
	acc = avalanche(acc);
	for(i = 8; i < n; i++)
		acc += mix16(in + 16*i, secret + 16*(i-8) + 3);
	acc += mix16(in+len-16, secret + Secretmin - 17);
	return avalanche(acc);
}

static void
accumulate512(u64 *acc, uchar *in, uchar *s)
{
	u64 v, k;
	int i;

	for(i = 0; i < 8; i++){
		v = get64(in + 8*i);
		k = v ^ get64(s + 8*i);
		acc[i ^ 1] += v;
		acc[i] += (u64)(u32)k * (k >> 32);
	}
}

static void
scramble(u64 *acc, uchar *s)
{
	int i;

	for(i = 0; i < 8; i++){
		acc[i] ^= acc[i] >> 47;
		acc[i] ^= get64(s + 8*i);
		acc[i] *= P32_1;
	}
}

static u64
hashlong(uchar *in, usize len)
{
	u64 acc[8], r;
	usize perblock, blocklen, nblocks, n, i, k;

	acc[0] = P32_3;
	acc[1] = P64_1;
	acc[2] = P64_2;
	acc[3] = P64_3;
	acc[4] = P64_4;
	acc[5] = P32_2;
	acc[6] = P64_5;
	acc[7] = P32_1;
	perblock = (sizeof secret - Stripe) / Consume;
	blocklen = Stripe * perblock;
	nblocks = (len-1) / blocklen;
	for(n = 0; n < nblocks; n++){
		for(k = 0; k < perblock; k++)
			accumulate512(acc, in + n*blocklen + k*Stripe, secret + k*Consume);
		scramble(acc, secret + sizeof secret - Stripe);
	}
	n = (len - 1 - blocklen*nblocks) / Stripe;
	for(k = 0; k < n; k++)
		accumulate512(acc, in + nblocks*blocklen + k*Stripe, secret + k*Consume);
	accumulate512(acc, in + len - Stripe, secret + sizeof secret - Stripe - 7);
	r = len * P64_1;
	for(i = 0; i < 4; i++)
		r += mulfold(acc[2*i] ^ get64(secret + 11 + 16*i), acc[2*i+1] ^ get64(secret + 11 + 16*i + 8));
	return avalanche(r);
}

u64
xxh3(uchar *in, usize len)
{
	if(len > 8 && len <= 16)
		return len9to16(in, len);
	if(len >= 4 && len <= 8)
		return len4to8(in, len);
	if(len > 0 && len < 4)
		return len1to3(in, len);
	if(len == 0)
		return avalanche64(get64(secret+56) ^ get64(secret+64));
	if(len <= 128)
		return len17to128(in, len);
	if(len <= Midmax)
		return len129to240(in, len);
	return hashlong(in, len);
}
