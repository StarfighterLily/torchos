#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * Random bytes, for #c/random. A ChaCha20 block (RFC 8439, 2.3) makes 64
 * bytes from a key: the first 32 are the next key, so what has been given
 * out can't be worked out from what's kept, and the rest are given out.
 * Before each read the key is stirred with the CPU's own random numbers,
 * where it has them, and with what interrupts have left in the pool: the
 * cycle counter at each, whose low bits nobody outside can know. Without
 * the first, what's read soon after boot is only as good as the second
 * and the clock: no key should be made from it then.
 */

static struct {
	Lock	l;
	u32	key[8];
	u64	count;
} rnd;

static u64 pool[4];
static u32 npool;

static u32
rotl(u32 v, int n)
{
	return v << n | v >> (32 - n);
}

#define QUARTER(a, b, c, d) \
	a += b; d = rotl(d ^ a, 16); \
	c += d; b = rotl(b ^ c, 12); \
	a += b; d = rotl(d ^ a, 8); \
	c += d; b = rotl(b ^ c, 7)

void
chachablock(u32 *key, u32 counter, u32 *nonce, u32 *out)
{
	u32 s[16], x[16];

	s[0] = 0x61707865;
	s[1] = 0x3320646e;
	s[2] = 0x79622d32;
	s[3] = 0x6b206574;
	memmove(s + 4, key, 32);
	s[12] = counter;
	memmove(s + 13, nonce, 12);
	memmove(x, s, sizeof x);
	for(int i = 0; i < 10; i++){
		QUARTER(x[0], x[4], x[8], x[12]);
		QUARTER(x[1], x[5], x[9], x[13]);
		QUARTER(x[2], x[6], x[10], x[14]);
		QUARTER(x[3], x[7], x[11], x[15]);
		QUARTER(x[0], x[5], x[10], x[15]);
		QUARTER(x[1], x[6], x[11], x[12]);
		QUARTER(x[2], x[7], x[8], x[13]);
		QUARTER(x[3], x[4], x[9], x[14]);
	}
	for(int i = 0; i < 16; i++)
		out[i] = x[i] + s[i];
}

/* at each interrupt, on any CPU: no lock, since two at once only stir differently */
void
randominput(u64 v)
{
	u64 *p;

	p = &pool[__atomic_fetch_add(&npool, 1, __ATOMIC_RELAXED) % nelem(pool)];
	*p = (*p << 19 | *p >> 45) ^ v * 0x9e3779b97f4a7c15ULL;
}

static void
stir(void)
{
	u64 in[4], v;

	for(int i = 0; i < (int)nelem(in); i++){
		in[i] = pool[i] ^ rnd.count;
		if(archrandom(&v))
			in[i] ^= v;
	}
	in[0] ^= cycles();
	in[1] ^= (u64)nsec();
	for(int i = 0; i < (int)nelem(rnd.key); i++)
		rnd.key[i] ^= (u32)(in[i/2] >> (i%2 * 32));
}

/* n bytes into the kernel's memory */
void
randomread(uchar *buf, usize n)
{
	static u32 nonce[3];
	u32 out[16];
	usize k;

	ilock(&rnd.l);
	stir();
	for(; n > 0; n -= k, buf += k){
		chachablock(rnd.key, (u32)rnd.count++, nonce, out);
		memmove(rnd.key, out, sizeof rnd.key);
		k = sizeof out - sizeof rnd.key;
		if(k > n)
			k = n;
		memmove(buf, out + nelem(rnd.key), k);
	}
	iunlock(&rnd.l);
}
