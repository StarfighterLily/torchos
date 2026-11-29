#include <u.h>
#include <libc.h>
#include "flate.h"

/*
 * Inflating (RFC 1951). Never asks for a byte it doesn't need, so what
 * follows the data is left for the caller. Short codes are looked up
 * by the bits to come, long ones worked out a bit at a time.
 */

enum {
	Win	= 32768,
	Maxbits	= 15,
	Fast	= 9,
	Nlit	= 288,
	Ndist	= 32,
	Nlen	= 19,
};

typedef struct Huff Huff;
struct Huff {
	u16	fast[1<<Fast];		/* sym<<4 | len, by the next bits; 0: none so short */
	u16	count[Maxbits+1];	/* codes of each length */
	u16	sym[Nlit];		/* in order of code */
};

typedef struct Inf Inf;
struct Inf {
	void	*r;
	int	(*get)(void*);
	void	*w;
	int	(*wr)(void*, void*, int);
	u32	bits;
	int	nbits;
	int	full;			/* the window has been filled once */
	int	p;			/* where in it the next byte goes */
	uchar	win[Win];
	Huff	lit;
	Huff	dist;
};

static const u16 lenbase[] = {
	3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258,
};
static const u8 lenextra[] = {
	0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
};
static const u16 distbase[] = {
	1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073,
	4097, 6145, 8193, 12289, 16385, 24577,
};
static const u8 distextra[] = {
	0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13,
};

static int
bad(char *what)
{
	werrstr("inflate: %s", what);
	return -1;
}

/* at least n bits */
static int
need(Inf *f, int n)
{
	int c;

	while(f->nbits < n){
		if((c = f->get(f->r)) < 0)
			return bad("the data ends early");
		f->bits |= (u32)c << f->nbits;
		f->nbits += 8;
	}
	return 0;
}

/* n bits, or -1 */
static int
take(Inf *f, int n)
{
	int v;

	if(need(f, n) < 0)
		return -1;
	v = f->bits & ((1U<<n) - 1);
	f->bits >>= n;
	f->nbits -= n;
	return v;
}

static int
flush(Inf *f)
{
	int n;

	n = f->p;
	f->p = 0;
	f->full = 1;
	if(n != 0 && f->wr(f->w, f->win, n) != n)
		return bad("write error");
	return 0;
}

static int
put(Inf *f, int c)
{
	f->win[f->p++] = c;
	return f->p == Win ? flush(f) : 0;
}

/* the codes of these lengths; -1 if there can't be such codes (whole: or they leave some bits no code) */
static int
mkhuff(Huff *h, u8 *len, int n, int whole)
{
	u16 offs[Maxbits+1], code[Maxbits+1];
	int left, used, c, rev;

	memset(h->count, 0, sizeof h->count);
	memset(h->fast, 0, sizeof h->fast);
	for(int i = 0; i < n; i++)
		h->count[len[i]]++;
	used = n - h->count[0];
	h->count[0] = 0;
	left = 1;
	for(int b = 1; b <= Maxbits; b++){
		left = 2*left - h->count[b];
		if(left < 0)
			return bad("too many codes");
	}
	/* codes that leave some are only ever one code of one bit, or none */
	if(left > 0 && (whole || !(used == 0 || (used == 1 && h->count[1] == 1))))
		return bad("too few codes");
	offs[1] = 0;
	code[1] = 0;
	for(int b = 1; b < Maxbits; b++){
		offs[b+1] = offs[b] + h->count[b];
		code[b+1] = (code[b] + h->count[b]) << 1;
	}
	for(int i = 0; i < n; i++){
		if(len[i] == 0)
			continue;
		h->sym[offs[len[i]]++] = i;
		c = code[len[i]]++;
		if(len[i] > Fast)
			continue;
		/* a code's first bit comes first, and bits come from the bottom */
		rev = 0;
		for(int b = 0; b < len[i]; b++)
			rev |= (c>>b & 1) << (len[i]-1-b);
		for(; rev < 1<<Fast; rev += 1<<len[i])
			h->fast[rev] = i<<4 | len[i];
	}
	return 0;
}

static int
decode(Inf *f, Huff *h)
{
	int e, n, code, first, index, c;

	for(;;){
		e = h->fast[f->bits & ((1<<Fast) - 1)];
		n = e & 15;
		if(n != 0 && n <= f->nbits){
			f->bits >>= n;
			f->nbits -= n;
			return e>>4;
		}
		if(f->nbits >= Fast)
			break;
		if(need(f, f->nbits + 1) < 0)
			return -1;
	}
	code = first = index = 0;
	for(int b = 1; b <= Maxbits; b++){
		if((c = take(f, 1)) < 0)
			return -1;
		code |= c;
		n = h->count[b];
		if(code - first < n)
			return h->sym[index + code - first];
		index += n;
		first = (first + n) << 1;
		code <<= 1;
	}
	return bad("not a code");
}

static int
codes(Inf *f)
{
	int s, n, d, x;

	for(;;){
		if((s = decode(f, &f->lit)) < 0)
			return -1;
		if(s < 256){
			if(put(f, s) < 0)
				return -1;
			continue;
		}
		if(s == 256)
			return 0;
		s -= 257;
		if(s >= (int)nelem(lenbase))
			return bad("not a length");
		if((x = take(f, lenextra[s])) < 0)
			return -1;
		n = lenbase[s] + x;
		if((s = decode(f, &f->dist)) < 0)
			return -1;
		if(s >= (int)nelem(distbase))
			return bad("not a distance");
		if((x = take(f, distextra[s])) < 0)
			return -1;
		d = distbase[s] + x;
		if(d > f->p && !f->full)
			return bad("a distance from before the data");
		while(n-- > 0)
			if(put(f, f->win[(f->p - d) & (Win-1)]) < 0)
				return -1;
	}
}

static int
stored(Inf *f)
{
	int n, m, c;

	take(f, f->nbits & 7);
	if((n = take(f, 16)) < 0 || (m = take(f, 16)) < 0)
		return -1;
	if((n ^ m) != 0xFFFF)
		return bad("a stored block's length is wrong");
	while(n-- > 0)
		if((c = take(f, 8)) < 0 || put(f, c) < 0)
			return -1;
	return 0;
}

static int
fixed(Inf *f)
{
	u8 len[Nlit];
	int i;

	for(i = 0; i < 144; i++)
		len[i] = 8;
	for(; i < 256; i++)
		len[i] = 9;
	for(; i < 280; i++)
		len[i] = 7;
	for(; i < Nlit; i++)
		len[i] = 8;
	if(mkhuff(&f->lit, len, Nlit, 1) < 0)
		return -1;
	memset(len, 5, Ndist);
	if(mkhuff(&f->dist, len, Ndist, 1) < 0)
		return -1;
	return codes(f);
}

static int
dynamic(Inf *f)
{
	static const u8 order[Nlen] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
	u8 len[Nlit+Ndist];
	int nlit, ndist, nlen, s, n, x, v;

	if((nlit = take(f, 5)) < 0 || (ndist = take(f, 5)) < 0 || (nlen = take(f, 4)) < 0)
		return -1;
	nlit += 257;
	ndist += 1;
	nlen += 4;
	if(nlit > 286 || ndist > 30)
		return bad("too many lengths");
	memset(len, 0, Nlen);
	for(int i = 0; i < nlen; i++){
		if((x = take(f, 3)) < 0)
			return -1;
		len[order[i]] = x;
	}
	if(mkhuff(&f->lit, len, Nlen, 1) < 0)
		return -1;
	for(int i = 0; i < nlit + ndist; i += n){
		if((s = decode(f, &f->lit)) < 0)
			return -1;
		n = 1;
		v = s;
		if(s >= 16){
			v = 0;
			if(s == 16){
				if(i == 0)
					return bad("a length again, with none before");
				v = len[i-1];
				n = 3 + (x = take(f, 2));
			}else if(s == 17)
				n = 3 + (x = take(f, 3));
			else
				n = 11 + (x = take(f, 7));
			if(x < 0)
				return -1;
			if(i + n > nlit + ndist)
				return bad("too many lengths");
		}
		memset(len + i, v, n);
	}
	if(len[256] == 0)
		return bad("no code for the end");
	if(mkhuff(&f->lit, len, nlit, 0) < 0 || mkhuff(&f->dist, len + nlit, ndist, 0) < 0)
		return -1;
	return codes(f);
}

int
inflate(void *w, int (*wr)(void*, void*, int), void *r, int (*get)(void*))
{
	Inf *f;
	int last, type, rv;

	if((f = malloc(sizeof *f)) == nil)
		return bad("out of memory");
	f->r = r;
	f->get = get;
	f->w = w;
	f->wr = wr;
	f->bits = 0;
	f->nbits = 0;
	f->full = 0;
	f->p = 0;
	do{
		rv = -1;
		if((last = take(f, 1)) < 0 || (type = take(f, 2)) < 0)
			break;
		switch(type){
		case 0:
			rv = stored(f);
			break;
		case 1:
			rv = fixed(f);
			break;
		case 2:
			rv = dynamic(f);
			break;
		default:
			rv = bad("not a kind of block");
			break;
		}
	}while(rv == 0 && !last);
	if(rv == 0)
		rv = flush(f);
	free(f);
	return rv;
}
