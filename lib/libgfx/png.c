#include <u.h>
#include <libc.h>
#include <flate.h>
#include "gfx.h"
#include "gfximpl.h"

/*
 * PNG (Portable Network Graphics, second edition: W3C and ISO/IEC 15948),
 * read and written, on libflate. Every kind of image is read: grey, grey
 * with alpha, colours, colours with alpha and a palette, at every depth
 * (sixteen bits cut to eight), interlaced or not, tRNS honoured. Chunks
 * that only say how to show it better (gamma and the rest) are skipped.
 * Written are RGB or RGBA, eight bits, not interlaced, each row filtered
 * by whichever filter leaves the least.
 */

enum {
	/* IHDR's colour types */
	Grey	= 0,
	Rgb	= 2,
	Palette	= 3,
	Greya	= 4,
	Rgba	= 6,

	Maxpixels = 64<<20,
	Maxinput = 64<<20,
	Outsize	= 8192,
	Adlermod = 65521,
};

static uchar sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};

typedef struct Dec Dec;
struct Dec {
	uchar	*p, *e;		/* the chunk being read, for inflate */
	uchar	*next, *end;	/* after it, and the file's end */
	int	w, h, depth, type, lace;
	int	nchan;
	u32	pal[256];
	int	npal;
	int	trns;		/* grey's or RGB's one transparent colour */
	u16	tcol[3];
	Image	*m;

	int	pass;		/* of seven, interlaced; else 7 */
	int	pw, ph;		/* the pass's size */
	int	y;
	uchar	*row, *prev;	/* with the filter's byte */
	int	nrow, have;	/* the row's bytes, and how many are in */
	int	done;
	u32	a, b;		/* the Adler checksum */
	char	*err;
};

/* Adam7: where each pass starts, and its steps */
static int x0[8] = {0, 4, 0, 2, 0, 1, 0, 0}, dx[8] = {8, 8, 4, 4, 2, 2, 1, 1};
static int y0[8] = {0, 0, 4, 0, 2, 0, 1, 0}, dy[8] = {8, 8, 8, 4, 4, 2, 2, 1};

static u32
be32(uchar *p)
{
	return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static void
put32(uchar *p, u32 v)
{
	p[0] = v >> 24;
	p[1] = v >> 16;
	p[2] = v >> 8;
	p[3] = v;
}

/* the next chunk: its type, its data from d->p to d->e; 0 at the end or if it's damaged */
static u32
chunk(Dec *d)
{
	u32 n, type;

	if(d->end - d->next < 12)
		return 0;
	n = be32(d->next);
	if(n > 0x7fffffff || (u64)(d->end - d->next) < (u64)n + 12)
		return 0;
	if(crc32(0, d->next + 4, n + 4) != be32(d->next + 8 + n)){
		d->err = "bad checksum";
		return 0;
	}
	type = be32(d->next + 4);
	d->p = d->next + 8;
	d->e = d->p + n;
	d->next += n + 12;
	return type;
}

#define TYPE(a, b, c, d) ((u32)(a) << 24 | (b) << 16 | (c) << 8 | (d))

static int
idatbyte(void *v)
{
	Dec *d;

	d = v;
	while(d->p == d->e)
		if(chunk(d) != TYPE('I', 'D', 'A', 'T')){
			d->p = d->e = nil;
			d->next = d->end;	/* no more */
			return -1;
		}
	return *d->p++;
}

/* the next pass with anything in it (the one pass, not interlaced): 0 if there are no more */
static int
nextpass(Dec *d)
{
	while(d->pass < 8){
		d->pw = (d->w - x0[d->pass] + dx[d->pass] - 1) / dx[d->pass];
		d->ph = (d->h - y0[d->pass] + dy[d->pass] - 1) / dy[d->pass];
		if(d->pw > 0 && d->ph > 0 && !(d->lace && d->pass == 7)){
			d->nrow = 1 + (int)(((vlong)d->pw * d->nchan * d->depth + 7) / 8);
			d->y = 0;
			d->have = 0;
			memset(d->prev, 0, d->nrow);
			return 1;
		}
		d->pass++;
	}
	d->done = 1;
	return 0;
}

int
paeth(int a, int b, int c)
{
	int p, pa, pb, pc;

	p = a + b - c;
	pa = p > a ? p - a : a - p;
	pb = p > b ? p - b : b - p;
	pc = p > c ? p - c : c - p;
	if(pa <= pb && pa <= pc)
		return a;
	return pb <= pc ? b : c;
}

static int
unfilter(Dec *d)
{
	uchar *r, *u;
	int n, bpp, l, ul;

	r = d->row + 1;
	u = d->prev + 1;
	n = d->nrow - 1;
	bpp = (d->nchan * d->depth + 7) / 8;
	for(int i = 0; i < n; i++){
		l = i >= bpp ? r[i-bpp] : 0;
		ul = i >= bpp ? u[i-bpp] : 0;
		switch(d->row[0]){
		case 0:
			break;
		case 1:
			r[i] += l;
			break;
		case 2:
			r[i] += u[i];
			break;
		case 3:
			r[i] += (l + u[i]) / 2;
			break;
		case 4:
			r[i] += paeth(l, u[i], ul);
			break;
		default:
			return -1;
		}
	}
	return 0;
}

/* sample i of the row, as it is */
static int
sample(Dec *d, int i)
{
	uchar *r;
	int bit;

	r = d->row + 1;
	if(d->depth == 16)
		return r[2*i] << 8 | r[2*i + 1];
	if(d->depth == 8)
		return r[i];
	bit = i * d->depth;
	return r[bit/8] >> (8 - d->depth - bit%8) & ((1 << d->depth) - 1);
}

/* as eight bits */
static u32
eight(Dec *d, int v)
{
	if(d->depth == 16)
		return v >> 8;
	return v * 255 / ((1 << d->depth) - 1);
}

static u32
pixel(Dec *d, int i)
{
	int s[4];
	u32 a, g;

	for(int k = 0; k < d->nchan; k++)
		s[k] = sample(d, i * d->nchan + k);
	a = 0xff;
	switch(d->type){
	case Grey:
		if(d->trns && s[0] == d->tcol[0])
			a = 0;
		g = eight(d, s[0]);
		return a << 24 | g << 16 | g << 8 | g;
	case Greya:
		g = eight(d, s[0]);
		return eight(d, s[1]) << 24 | g << 16 | g << 8 | g;
	case Palette:
		return s[0] < d->npal ? d->pal[s[0]] : 0xff000000;
	case Rgb:
		if(d->trns && s[0] == d->tcol[0] && s[1] == d->tcol[1] && s[2] == d->tcol[2])
			a = 0;
		break;
	default:
		a = eight(d, s[3]);
	}
	return a << 24 | eight(d, s[0]) << 16 | eight(d, s[1]) << 8 | eight(d, s[2]);
}

static int
dorow(Dec *d)
{
	uchar *t;
	u32 *out, v;

	if(unfilter(d) < 0){
		d->err = "bad filter";
		return -1;
	}
	out = d->m->pix + (vlong)(y0[d->pass] + d->y * dy[d->pass]) * d->m->stride + x0[d->pass];
	for(int i = 0; i < d->pw; i++){
		v = pixel(d, i);
		if(v < 0xff000000)
			d->m->alpha = 1;
		out[i * dx[d->pass]] = v;
	}
	t = d->row;
	d->row = d->prev;
	d->prev = t;
	d->have = 0;
	if(++d->y == d->ph){
		d->pass++;
		nextpass(d);
	}
	return 0;
}

/* some of the image, inflated */
static int
take(void *v, void *buf, int n)
{
	uchar *p;
	Dec *d;
	int k;

	d = v;
	p = buf;
	for(int i = 0; i < n; i++){
		d->a = (d->a + p[i]) % Adlermod;
		d->b = (d->b + d->a) % Adlermod;
	}
	for(int i = 0; i < n && !d->done; i += k){
		k = d->nrow - d->have;
		if(k > n - i)
			k = n - i;
		memmove(d->row + d->have, p + i, k);
		d->have += k;
		if(d->have == d->nrow && dorow(d) < 0)
			return -1;
	}
	return n;
}

static int
header(Dec *d)
{
	static uchar depths[] = {[Grey] = 1|2|4|8|16, [Rgb] = 8|16, [Palette] = 1|2|4|8, [Greya] = 8|16, [Rgba] = 8|16};
	static uchar chans[] = {[Grey] = 1, [Rgb] = 3, [Palette] = 1, [Greya] = 2, [Rgba] = 4};
	u32 w, h;

	if(chunk(d) != TYPE('I', 'H', 'D', 'R') || d->e - d->p != 13)
		return -1;
	w = be32(d->p);
	h = be32(d->p + 4);
	d->depth = d->p[8];
	d->type = d->p[9];
	d->lace = d->p[12];
	if(w == 0 || h == 0 || w > Imgmax || h > Imgmax || (u64)w * h > Maxpixels)
		return -1;
	if(d->type >= (int)sizeof depths || (d->depth & (d->depth - 1)) != 0 || (depths[d->type] & d->depth) == 0
	|| d->p[10] != 0 || d->p[11] != 0 || d->lace > 1)
		return -1;
	d->w = w;
	d->h = h;
	d->nchan = chans[d->type];
	return 0;
}

/* the chunks before the image: the palette and what's transparent. d->p is at the first IDAT then */
static int
ancillary(Dec *d)
{
	u32 t;
	int n;

	while((t = chunk(d)) != 0){
		n = d->e - d->p;
		switch(t){
		case TYPE('I', 'D', 'A', 'T'):
			return d->type == Palette && d->npal == 0 ? -1 : 0;
		case TYPE('P', 'L', 'T', 'E'):
			if(n % 3 != 0 || n > 3*256 || n == 0)
				return -1;
			d->npal = n / 3;
			for(int i = 0; i < d->npal; i++)
				d->pal[i] = 0xff000000 | (u32)d->p[3*i] << 16 | d->p[3*i+1] << 8 | d->p[3*i+2];
			break;
		case TYPE('t', 'R', 'N', 'S'):
			if(d->type == Palette){
				if(n > d->npal)
					return -1;
				for(int i = 0; i < n; i++)
					d->pal[i] = (d->pal[i] & 0xffffff) | (u32)d->p[i] << 24;
			}else if((d->type == Grey && n == 2) || (d->type == Rgb && n == 6)){
				d->trns = 1;
				for(int i = 0; i < n/2; i++)
					d->tcol[i] = d->p[2*i] << 8 | d->p[2*i+1];
			}else
				return -1;
			break;
		default:
			if((t >> 29 & 1) == 0)
				return -1;	/* critical, and not one we know */
		}
	}
	return -1;
}

Image*
pngdecode(uchar *buf, long n)
{
	Dec d;
	u32 want;
	int cmf, flg;

	memset(&d, 0, sizeof d);
	if(n < (long)sizeof sig || memcmp(buf, sig, sizeof sig) != 0){
		werrstr("not a PNG");
		return nil;
	}
	d.next = buf + sizeof sig;
	d.end = buf + n;
	d.a = 1;
	if(header(&d) < 0 || ancillary(&d) < 0){
		werrstr("bad PNG: %s", d.err != nil ? d.err : "header");
		return nil;
	}
	if((d.m = imgalloc(d.w, d.h)) == nil)
		return nil;
	d.row = malloc((usize)d.w * 8 + 1);
	d.prev = malloc((usize)d.w * 8 + 1);
	if(d.row == nil || d.prev == nil)
		goto fail;
	d.pass = d.lace ? 0 : 7;
	nextpass(&d);
	cmf = idatbyte(&d);
	flg = idatbyte(&d);
	if(cmf < 0 || flg < 0 || (cmf & 0xf) != 8 || (cmf << 8 | flg) % 31 != 0 || (flg & 0x20)){
		d.err = "bad compression";
		goto bad;
	}
	if(inflate(&d, take, &d, idatbyte) < 0){
		if(d.err == nil)
			d.err = "bad compression";
		goto bad;
	}
	if(!d.done){
		d.err = "the image is cut short";
		goto bad;
	}
	want = 0;
	for(int i = 0; i < 4; i++)
		want = want << 8 | (idatbyte(&d) & 0xff);
	if(want != (d.b << 16 | d.a)){
		d.err = "bad checksum";
		goto bad;
	}
	free(d.row);
	free(d.prev);
	return d.m;
bad:
	werrstr("bad PNG: %s", d.err);
fail:
	free(d.row);
	free(d.prev);
	imgfree(d.m);
	return nil;
}

/*
 * Writing.
 */
typedef struct Enc Enc;
struct Enc {
	Image	*m;
	int	bpp;
	int	(*wr)(void*, void*, int);
	void	*aux;
	uchar	out[4 + 4 + Outsize + 4];	/* an IDAT being filled */
	int	nout;
	u32	a, b;
	int	y;
	uchar	*raw, *prev, *best, *try;
	int	nrow, off;	/* of best, and how much of it deflate has taken */
};

static int
putchunk(Enc *e, char *type, uchar *data, int n)
{
	uchar h[8], t[4];
	u32 c;

	put32(h, n);
	memmove(h + 4, type, 4);
	c = crc32(0, h + 4, 4);
	if(n > 0)
		c = crc32(c, data, n);
	put32(t, c);
	if(e->wr(e->aux, h, 8) < 0 || (n > 0 && e->wr(e->aux, data, n) < 0) || e->wr(e->aux, t, 4) < 0)
		return -1;
	return 0;
}

static int
putidat(void *v, void *buf, int n)
{
	uchar *p;
	Enc *e;
	int k;

	e = v;
	p = buf;
	for(int i = 0; i < n; i += k){
		k = Outsize - e->nout;
		if(k > n - i)
			k = n - i;
		memmove(e->out + e->nout, p + i, k);
		e->nout += k;
		if(e->nout == Outsize){
			if(putchunk(e, "IDAT", e->out, e->nout) < 0)
				return -1;
			e->nout = 0;
		}
	}
	return n;
}

/* the next row filtered each way, and the one whose bytes are least (as signed) kept */
static void
nextrow(Enc *e)
{
	uchar *t;
	u32 *pix, v, sum, least;
	int n, a, b, c, p;

	t = e->prev;
	e->prev = e->raw;
	e->raw = t;
	n = e->nrow - 1;
	pix = e->m->pix + (vlong)e->y * e->m->stride;
	t = e->raw;
	for(int x = 0; x < e->m->w; x++){
		v = pix[x];
		*t++ = v >> 16;
		*t++ = v >> 8;
		*t++ = v;
		if(e->bpp == 4)
			*t++ = v >> 24;
	}
	least = ~0U;
	for(int f = 0; f < 5; f++){
		sum = 0;
		e->try[0] = f;
		for(int i = 0; i < n; i++){
			a = i >= e->bpp ? e->raw[i - e->bpp] : 0;
			b = e->y > 0 ? e->prev[i] : 0;
			c = i >= e->bpp && e->y > 0 ? e->prev[i - e->bpp] : 0;
			p = f == 0 ? 0 : f == 1 ? a : f == 2 ? b : f == 3 ? (a + b)/2 : paeth(a, b, c);
			e->try[i+1] = e->raw[i] - p;
			sum += (s8)e->try[i+1] < 0 ? -(s8)e->try[i+1] : (s8)e->try[i+1];
		}
		if(sum < least){
			least = sum;
			t = e->best;
			e->best = e->try;
			e->try = t;
		}
	}
	e->y++;
	e->off = 0;
}

static int
getrow(void *v, void *buf, int n)
{
	uchar *p;
	Enc *e;

	e = v;
	if(e->off == e->nrow){
		if(e->y == e->m->h)
			return 0;
		nextrow(e);
	}
	if(n > e->nrow - e->off)
		n = e->nrow - e->off;
	p = buf;
	memmove(p, e->best + e->off, n);
	e->off += n;
	for(int i = 0; i < n; i++){
		e->a = (e->a + p[i]) % Adlermod;
		e->b = (e->b + e->a) % Adlermod;
	}
	return n;
}

int
pngencode(Image *m, int (*wr)(void*, void*, int), void *aux)
{
	uchar h[13], z[4];
	Enc *e;
	int r;

	if(m->w <= 0 || m->h <= 0){
		werrstr("an empty image");
		return -1;
	}
	if((e = mallocz(sizeof *e, 1)) == nil)
		return -1;
	r = -1;
	e->m = m;
	e->wr = wr;
	e->aux = aux;
	e->bpp = m->alpha ? 4 : 3;
	e->nrow = m->w * e->bpp + 1;
	e->off = e->nrow;
	e->a = 1;
	e->raw = mallocz(e->nrow, 1);
	e->prev = mallocz(e->nrow, 1);
	e->best = malloc(e->nrow);
	e->try = malloc(e->nrow);
	if(e->raw == nil || e->prev == nil || e->best == nil || e->try == nil)
		goto out;
	put32(h, m->w);
	put32(h + 4, m->h);
	h[8] = 8;
	h[9] = m->alpha ? Rgba : Rgb;
	h[10] = h[11] = h[12] = 0;
	z[0] = 0x78;
	z[1] = 0x9c;
	if(wr(aux, sig, sizeof sig) < 0 || putchunk(e, "IHDR", h, sizeof h) < 0 || putidat(e, z, 2) < 0
	|| deflate(e, putidat, 6, e, getrow) < 0)
		goto out;
	put32(z, e->b << 16 | e->a);
	if(putidat(e, z, 4) < 0 || (e->nout > 0 && putchunk(e, "IDAT", e->out, e->nout) < 0) || putchunk(e, "IEND", nil, 0) < 0)
		goto out;
	r = 0;
out:
	free(e->raw);
	free(e->prev);
	free(e->best);
	free(e->try);
	free(e);
	return r;
}
