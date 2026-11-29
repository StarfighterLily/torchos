#include <u.h>
#include <libc.h>
#include "flate.h"

/*
 * Deflating (RFC 1951). The input is taken a block at a time, each
 * written the smallest of the three ways: stored, with the fixed codes,
 * or with codes of its own. Strings seen before are found by chains of
 * the places that hash the same three bytes; a match is put off a byte
 * if a longer one starts there (the level says how hard to look).
 */

enum {
	Hist	= 32768,	/* how far back a match may be */
	Blk	= 60000,	/* a block: less than the 65535 a stored one may be */
	Minmatch = 3,
	Maxmatch = 258,
	Toofar	= 4096,		/* a match of 3 further back than this costs more than three literals */
	Hbits	= 15,
	Nlit	= 286,
	Ndist	= 30,
	Nlen	= 19,
	Maxbits	= 15,
	Maxlenbits = 7,
};

typedef struct Level Level;
struct Level {
	int	chain;		/* places tried, at most */
	int	nice;		/* a match this long is good enough */
	int	lazy;		/* look a byte on from matches shorter than this */
};

static const Level levels[] = {
	{ 4, 8, 0 }, { 5, 16, 0 }, { 6, 32, 0 }, { 16, 16, 4 }, { 16, 32, 16 },
	{ 128, 128, 16 }, { 256, 128, 32 }, { 1024, 258, 128 }, { 4096, 258, 258 },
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

typedef struct Code Code;
struct Code {
	u16	code;		/* its bits in the order they're written */
	u8	len;
};

typedef struct Def Def;
struct Def {
	void	*w;
	int	(*wr)(void*, void*, int);
	Level	lv;
	int	err;
	u64	bits;
	int	nbits;
	int	nout;
	uchar	out[8192];
	uchar	buf[Hist+Blk];
	int	start;			/* the block is buf[start..end), the bytes before it the history */
	int	end;
	int	inserted;		/* places before this are in the chains */
	int	head[1<<Hbits];		/* -1: none */
	int	prev[Hist+Blk];
	u32	tok[Blk+1];		/* a literal, or len<<16 | dist */
	int	ntok;
	u32	litfreq[Nlit];
	u32	distfreq[Ndist];
	Code	lit[Nlit+2];
	Code	dist[Ndist+2];
	u8	lencode[Maxmatch+1];	/* a length's code, less 257 */
	u8	distcode[512];		/* a distance's: by d-1, or 256 + (d-1)>>7 */
};

static void
flush(Def *d)
{
	if(d->nout != 0 && !d->err && d->wr(d->w, d->out, d->nout) != d->nout){
		werrstr("deflate: write error");
		d->err = 1;
	}
	d->nout = 0;
}

static void
putbits(Def *d, u32 v, int n)
{
	d->bits |= (u64)v << d->nbits;
	d->nbits += n;
	while(d->nbits >= 8){
		if(d->nout == sizeof d->out)
			flush(d);
		d->out[d->nout++] = d->bits;
		d->bits >>= 8;
		d->nbits -= 8;
	}
}

static void
putcode(Def *d, Code c)
{
	putbits(d, c.code, c.len);
}

/* bits of 0 up to a byte's end */
static void
align(Def *d)
{
	if(d->nbits != 0)
		putbits(d, 0, 8 - d->nbits);
}

static uint
hash(uchar *p)
{
	return ((u32)(p[0] | p[1]<<8 | p[2]<<16) * 0x9E3779B1U) >> (32 - Hbits);
}

/* the places before at put in the chains */
static void
insert(Def *d, int at)
{
	uint h;

	if(at > d->end - (Minmatch-1))
		at = d->end - (Minmatch-1);
	for(; d->inserted < at; d->inserted++){
		h = hash(d->buf + d->inserted);
		d->prev[d->inserted] = d->head[h];
		d->head[h] = d->inserted;
	}
}

/* the longest match at at that's longer than best: its length (0 if none), and how far back */
static int
longest(Def *d, int at, int best, int *dist)
{
	uchar *p, *q;
	int i, n, max, found;

	max = d->end - at;
	if(max > Maxmatch)
		max = Maxmatch;
	if(max < Minmatch || best >= max)
		return 0;
	if(best < Minmatch-1)
		best = Minmatch-1;
	found = 0;
	p = d->buf + at;
	i = d->head[hash(p)];
	for(int tries = d->lv.chain; i >= 0 && at - i <= Hist && tries > 0; tries--, i = d->prev[i]){
		q = d->buf + i;
		if(q[best] != p[best] || q[0] != p[0])
			continue;
		for(n = 1; n < max && q[n] == p[n]; n++)
			;
		if(n <= best || (n == Minmatch && at - i > Toofar))
			continue;
		best = found = n;
		*dist = at - i;
		if(n >= d->lv.nice || n == max)
			break;
	}
	return found;
}

static int
distsym(Def *d, int dist)
{
	dist--;
	return d->distcode[dist < 256 ? dist : 256 + (dist>>7)];
}

static void
literal(Def *d, int c)
{
	d->tok[d->ntok++] = c;
	d->litfreq[c]++;
}

static void
match(Def *d, int len, int dist)
{
	d->tok[d->ntok++] = len<<16 | dist;
	d->litfreq[257 + d->lencode[len]]++;
	d->distfreq[distsym(d, dist)]++;
}

/* the block as tokens */
static void
tokens(Def *d)
{
	int at, n, dist, n1, dist1;

	d->ntok = 0;
	memset(d->litfreq, 0, sizeof d->litfreq);
	memset(d->distfreq, 0, sizeof d->distfreq);
	dist = dist1 = 0;
	for(at = d->start; at < d->end;){
		insert(d, at);
		n = longest(d, at, 0, &dist);
		while(n != 0 && n < d->lv.lazy){
			insert(d, at + 1);
			n1 = longest(d, at + 1, n, &dist1);
			if(n1 == 0)
				break;
			literal(d, d->buf[at++]);
			n = n1;
			dist = dist1;
		}
		if(n != 0){
			match(d, n, dist);
			at += n;
		}else
			literal(d, d->buf[at++]);
	}
	insert(d, d->end);
	d->litfreq[256]++;
}

/*
 * The lengths of the best codes for these frequencies, none longer than
 * max: Huffman's, made to fit if they don't by lengthening the rarest
 * of the shorter ones. One thing alone has a code of one bit.
 */
static void
lengths(u32 *freq, int n, int max, Code *code)
{
	u64 weight[2*Nlit];
	int sym[Nlit], parent[2*Nlit], depth[2*Nlit];
	int nsym, i, j, k, leaf, node, t;
	u32 space;

	nsym = 0;
	for(i = 0; i < n; i++){
		code[i].len = 0;
		if(freq[i] == 0)
			continue;
		/* kept in order of frequency */
		for(j = nsym++; j > 0 && freq[sym[j-1]] > freq[i]; j--)
			sym[j] = sym[j-1];
		sym[j] = i;
	}
	if(nsym == 0)
		return;
	if(nsym == 1){
		code[sym[0]].len = 1;
		return;
	}
	/* the two lightest joined till there's one: leaves and joined nodes each come in order of weight */
	for(i = 0; i < nsym; i++)
		weight[i] = freq[sym[i]];
	leaf = 0;
	node = nsym;
	for(k = nsym; k < 2*nsym - 1; k++){
		weight[k] = 0;
		for(t = 0; t < 2; t++){
			if(leaf < nsym && (node == k || weight[leaf] <= weight[node]))
				j = leaf++;
			else
				j = node++;
			weight[k] += weight[j];
			parent[j] = k;
		}
	}
	depth[2*nsym - 2] = 0;
	for(i = 2*nsym - 3; i >= 0; i--)
		depth[i] = depth[parent[i]] + 1;
	/* the space the codes take, of 1<<max: too much only if some were too long */
	space = 0;
	for(i = 0; i < nsym; i++){
		if(depth[i] > max)
			depth[i] = max;
		space += 1U << (max - depth[i]);
	}
	for(i = 0; space > 1U<<max;){
		/* the rarest that isn't as long as it can be; frequencies rise, so depths fall, with i */
		while(depth[i] == max)
			i++;
		depth[i]++;
		space -= 1U << (max - depth[i]);
	}
	for(i = nsym - 1; i >= 0; i--)
		while(depth[i] > 1 && space + (1U << (max - depth[i])) <= 1U<<max){
			space += 1U << (max - depth[i]);
			depth[i]--;
		}
	for(i = 0; i < nsym; i++)
		code[sym[i]].len = depth[i];
}

/* the codes themselves, by length, then in order (RFC 1951, 3.2.2) */
static void
assign(Code *code, int n)
{
	int count[Maxbits+1], next[Maxbits+1], c, rev;

	memset(count, 0, sizeof count);
	for(int i = 0; i < n; i++)
		count[code[i].len]++;
	count[0] = 0;
	next[0] = 0;
	for(int b = 1; b <= Maxbits; b++)
		next[b] = (next[b-1] + count[b-1]) << 1;
	for(int i = 0; i < n; i++){
		if(code[i].len == 0)
			continue;
		c = next[code[i].len]++;
		rev = 0;
		for(int b = 0; b < code[i].len; b++)
			rev |= (c>>b & 1) << (code[i].len-1-b);
		code[i].code = rev;
	}
}

static void
fixedcodes(Code *lit, Code *dist)
{
	int i;

	for(i = 0; i < Nlit+2; i++)
		lit[i].len = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
	for(i = 0; i < Ndist+2; i++)
		dist[i].len = 5;
	assign(lit, Nlit+2);
	assign(dist, Ndist+2);
}

/* the bits the tokens take in these codes, with the lengths' and distances' extra ones */
static u64
size(Def *d, Code *lit, Code *dist)
{
	u64 n;

	n = 0;
	for(int i = 0; i < Nlit; i++)
		n += (u64)d->litfreq[i] * (lit[i].len + (i > 256 ? lenextra[i-257] : 0));
	for(int i = 0; i < Ndist; i++)
		n += (u64)d->distfreq[i] * (dist[i].len + distextra[i]);
	return n;
}

static void
putblock(Def *d, Code *lit, Code *dist)
{
	u32 t;
	int s, len, di;

	for(int i = 0; i < d->ntok; i++){
		t = d->tok[i];
		if(t < 256){
			putcode(d, lit[t]);
			continue;
		}
		len = t>>16;
		di = t & 0xFFFF;
		s = d->lencode[len];
		putcode(d, lit[257 + s]);
		putbits(d, len - lenbase[s], lenextra[s]);
		s = distsym(d, di);
		putcode(d, dist[s]);
		putbits(d, di - distbase[s], distextra[s]);
	}
	putcode(d, lit[256]);
}

/* the lengths of the codes, runs of them short: each of out is code | extra bits' value << 8 */
static int
runs(u8 *len, int n, u16 *out)
{
	int nout, k;

	nout = 0;
	for(int i = 0; i < n; i += k){
		for(k = 1; i + k < n && len[i+k] == len[i]; k++)
			;
		if(len[i] == 0 && k >= 11){
			if(k > 138)
				k = 138;
			out[nout++] = 18 | (k-11)<<8;
		}else if(len[i] == 0 && k >= 3)
			out[nout++] = 17 | (k-3)<<8;
		else if(k >= 4){
			/* the first as itself, then 3 to 6 more */
			out[nout++] = len[i];
			if(k > 7)
				k = 7;
			out[nout++] = 16 | (k-4)<<8;
		}else{
			k = 1;
			out[nout++] = len[i];
		}
	}
	return nout;
}

static int
xbits(int c)
{
	return c == 16 ? 2 : c == 17 ? 3 : c == 18 ? 7 : 0;
}

static void
block(Def *d, int last)
{
	static const u8 order[Nlen] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
	Code flit[Nlit+2], fdist[Ndist+2], lcode[Nlen];
	u8 len[Nlit+Ndist];
	u16 run[Nlit+Ndist];
	u32 lfreq[Nlen];
	u64 dyn, fix, raw;
	int nlit, ndist, nlen, nrun, n;

	tokens(d);
	lengths(d->litfreq, Nlit, Maxbits, d->lit);
	lengths(d->distfreq, Ndist, Maxbits, d->dist);
	assign(d->lit, Nlit);
	assign(d->dist, Ndist);
	for(nlit = Nlit; nlit > 257 && d->lit[nlit-1].len == 0; nlit--)
		;
	for(ndist = Ndist; ndist > 1 && d->dist[ndist-1].len == 0; ndist--)
		;
	for(int i = 0; i < nlit; i++)
		len[i] = d->lit[i].len;
	for(int i = 0; i < ndist; i++)
		len[nlit+i] = d->dist[i].len;
	nrun = runs(len, nlit + ndist, run);
	memset(lfreq, 0, sizeof lfreq);
	for(int i = 0; i < nrun; i++)
		lfreq[run[i] & 0xFF]++;
	lengths(lfreq, Nlen, Maxlenbits, lcode);
	assign(lcode, Nlen);
	for(nlen = Nlen; nlen > 4 && lcode[order[nlen-1]].len == 0; nlen--)
		;
	dyn = 5 + 5 + 4 + 3*nlen + size(d, d->lit, d->dist);
	for(int i = 0; i < Nlen; i++)
		dyn += (u64)lfreq[i] * (lcode[i].len + xbits(i));
	fixedcodes(flit, fdist);
	fix = size(d, flit, fdist);
	n = d->end - d->start;
	raw = 7 + 32 + 8*(u64)n;

	putbits(d, last, 1);
	if(raw <= fix && raw <= dyn){
		putbits(d, 0, 2);
		align(d);
		putbits(d, n, 16);
		putbits(d, n ^ 0xFFFF, 16);
		for(int i = d->start; i < d->end; i++)
			putbits(d, d->buf[i], 8);
	}else if(fix <= dyn){
		putbits(d, 1, 2);
		putblock(d, flit, fdist);
	}else{
		putbits(d, 2, 2);
		putbits(d, nlit - 257, 5);
		putbits(d, ndist - 1, 5);
		putbits(d, nlen - 4, 4);
		for(int i = 0; i < nlen; i++)
			putbits(d, lcode[order[i]].len, 3);
		for(int i = 0; i < nrun; i++){
			putcode(d, lcode[run[i] & 0xFF]);
			putbits(d, run[i]>>8, xbits(run[i] & 0xFF));
		}
		putblock(d, d->lit, d->dist);
	}
}

/* what was the block becomes history, at the bottom */
static void
slide(Def *d)
{
	int by;

	by = d->end - Hist;
	if(by <= 0){
		d->start = d->end;
		return;
	}
	memmove(d->buf, d->buf + by, Hist);
	for(int i = 0; i < 1<<Hbits; i++)
		d->head[i] = d->head[i] >= by ? d->head[i] - by : -1;
	for(int i = 0; i < Hist; i++)
		d->prev[i] = d->prev[i+by] >= by ? d->prev[i+by] - by : -1;
	d->inserted -= by;
	d->start = d->end = Hist;
}

int
deflate(void *w, int (*wr)(void*, void*, int), int level, void *r, int (*rd)(void*, void*, int))
{
	Def *d;
	int n, eof, rv;

	if((d = malloc(sizeof *d)) == nil){
		werrstr("deflate: out of memory");
		return -1;
	}
	d->w = w;
	d->wr = wr;
	d->lv = levels[level < 1 ? 0 : level > 9 ? 8 : level - 1];
	d->err = 0;
	d->bits = 0;
	d->nbits = 0;
	d->nout = 0;
	d->start = d->end = d->inserted = 0;
	for(int i = 0; i < 1<<Hbits; i++)
		d->head[i] = -1;
	n = 0;
	for(int i = Minmatch; i <= Maxmatch; i++){
		if(n+1 < (int)nelem(lenbase) && i >= lenbase[n+1])
			n++;
		d->lencode[i] = n;
	}
	n = 0;
	for(int i = 1; i <= Hist; i++){
		if(n+1 < Ndist && i >= distbase[n+1])
			n++;
		d->distcode[i-1 < 256 ? i-1 : 256 + ((i-1)>>7)] = n;
	}
	eof = 0;
	while(!eof && !d->err){
		while(d->end - d->start < Blk){
			n = rd(r, d->buf + d->end, Blk - (d->end - d->start));
			if(n < 0)
				d->err = 1;
			if(n <= 0){
				eof = 1;
				break;
			}
			d->end += n;
		}
		if(!d->err)
			block(d, eof);
		slide(d);
	}
	align(d);
	flush(d);
	rv = d->err ? -1 : 0;
	free(d);
	return rv;
}
