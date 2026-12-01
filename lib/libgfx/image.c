#include <u.h>
#include <libc.h>
#include "gfx.h"

/*
 * Rectangles, images, and what's made of whole rows of pixels: fills,
 * copies, blends, scaling. The loops over a row are plain, and the
 * compiler makes SSE2 or NEON of them.
 */

Rect
rect(int x0, int y0, int x1, int y1)
{
	return (Rect){x0, y0, x1, y1};
}

Rect
rectat(int x, int y, int w, int h)
{
	return (Rect){x, y, x + w, y + h};
}

int
rectempty(Rect r)
{
	return r.x0 >= r.x1 || r.y0 >= r.y1;
}

int
recthas(Rect r, int x, int y)
{
	return x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1;
}

Rect
rectisect(Rect a, Rect b)
{
	if(b.x0 > a.x0)
		a.x0 = b.x0;
	if(b.y0 > a.y0)
		a.y0 = b.y0;
	if(b.x1 < a.x1)
		a.x1 = b.x1;
	if(b.y1 < a.y1)
		a.y1 = b.y1;
	if(rectempty(a))
		return (Rect){0, 0, 0, 0};
	return a;
}

Rect
rectunion(Rect a, Rect b)
{
	if(rectempty(a))
		return b;
	if(rectempty(b))
		return a;
	if(b.x0 < a.x0)
		a.x0 = b.x0;
	if(b.y0 < a.y0)
		a.y0 = b.y0;
	if(b.x1 > a.x1)
		a.x1 = b.x1;
	if(b.y1 > a.y1)
		a.y1 = b.y1;
	return a;
}

Rect
rectinset(Rect r, int n)
{
	return (Rect){r.x0 + n, r.y0 + n, r.x1 - n, r.y1 - n};
}

Image*
imgof(u32 *pix, int w, int h, int stride)
{
	Image *m;

	if((m = mallocz(sizeof *m, 1)) == nil)
		return nil;
	m->pix = pix;
	m->w = w;
	m->h = h;
	m->stride = stride;
	m->clip = rect(0, 0, w, h);
	return m;
}

Image*
imgalloc(int w, int h)
{
	Image *m;
	u32 *pix;

	if(w < 0 || h < 0 || w > Imgmax || h > Imgmax){
		werrstr("image too big");
		return nil;
	}
	if((pix = mallocz((usize)w * h * sizeof *pix + sizeof *pix, 1)) == nil)
		return nil;
	if((m = imgof(pix, w, h, w)) == nil){
		free(pix);
		return nil;
	}
	m->own = 1;
	return m;
}

void
imgfree(Image *m)
{
	if(m == nil)
		return;
	if(m->own)
		free(m->pix);
	free(m);
}

Rect
imgrect(Image *m)
{
	return rect(0, 0, m->w, m->h);
}

static Rect
clipped(Image *m, Rect r)
{
	return rectisect(rectisect(r, imgrect(m)), m->clip);
}

static u32*
at(Image *m, int x, int y)
{
	return m->pix + (vlong)y * m->stride + x;
}

void
imgfill(Image *m, Rect r, u32 c)
{
	u32 *p;
	int w;

	r = clipped(m, r);
	w = r.x1 - r.x0;
	for(int y = r.y0; y < r.y1; y++){
		p = at(m, r.x0, y);
		for(int i = 0; i < w; i++)
			p[i] = c;
	}
}

/* s over d, by s's alpha; what's under stays as opaque as it was or becomes more so */
static u32
over(u32 d, u32 s)
{
	u32 a, rb, g, da;

	a = s >> 24;
	if(a == 0xff)
		return s;
	if(a == 0)
		return d;
	a += a >> 7;		/* 0 to 256 */
	rb = ((s & 0xff00ff) * a + (d & 0xff00ff) * (256 - a)) >> 8 & 0xff00ff;
	g = ((s & 0xff00) * a + (d & 0xff00) * (256 - a)) >> 8 & 0xff00;
	da = d >> 24;
	da += (255 - da) * a >> 8;
	return da << 24 | rb | g;
}

void
imgblend(Image *m, Rect r, u32 c)
{
	u32 *p;
	int w;

	r = clipped(m, r);
	w = r.x1 - r.x0;
	for(int y = r.y0; y < r.y1; y++){
		p = at(m, r.x0, y);
		for(int i = 0; i < w; i++)
			p[i] = over(p[i], c);
	}
}

void
imgborder(Image *m, Rect r, int n, u32 c)
{
	if(r.x1 - r.x0 <= 2*n || r.y1 - r.y0 <= 2*n){
		imgfill(m, r, c);
		return;
	}
	imgfill(m, rect(r.x0, r.y0, r.x1, r.y0 + n), c);
	imgfill(m, rect(r.x0, r.y1 - n, r.x1, r.y1), c);
	imgfill(m, rect(r.x0, r.y0 + n, r.x0 + n, r.y1 - n), c);
	imgfill(m, rect(r.x1 - n, r.y0 + n, r.x1, r.y1 - n), c);
}

/* the part of r, in src, that lands in dst with its corner at *x, *y, which move with it */
static Rect
place(Image *dst, int *x, int *y, Image *src, Rect r)
{
	Rect s, d;

	s = rectisect(r, imgrect(src));
	if(rectempty(s))
		return s;
	*x += s.x0 - r.x0;
	*y += s.y0 - r.y0;
	d = clipped(dst, rectat(*x, *y, s.x1 - s.x0, s.y1 - s.y0));
	if(rectempty(d))
		return d;
	s.x0 += d.x0 - *x;
	s.y0 += d.y0 - *y;
	*x = d.x0;
	*y = d.y0;
	s.x1 = s.x0 + d.x1 - d.x0;
	s.y1 = s.y0 + d.y1 - d.y0;
	return s;
}

void
imgcopy(Image *dst, int x, int y, Image *src, Rect r)
{
	u32 *d, *s;
	int w, h, dy;

	r = place(dst, &x, &y, src, r);
	w = r.x1 - r.x0;
	h = r.y1 - r.y0;
	/* when it's one image, from the end that doesn't overwrite what's still to be copied */
	dy = dst->pix == src->pix && y > r.y0 ? -1 : 1;
	for(int i = dy > 0 ? 0 : h-1; i >= 0 && i < h; i += dy){
		d = at(dst, x, y + i);
		s = at(src, r.x0, r.y0 + i);
		if(dst->pix == src->pix && d > s && d < s + w)
			for(int j = w-1; j >= 0; j--)
				d[j] = s[j];
		else
			for(int j = 0; j < w; j++)
				d[j] = s[j];
	}
}

void
imgover(Image *dst, int x, int y, Image *src, Rect r)
{
	u32 *d, *s;
	int w, h;

	r = place(dst, &x, &y, src, r);
	w = r.x1 - r.x0;
	h = r.y1 - r.y0;
	for(int i = 0; i < h; i++){
		d = at(dst, x, y + i);
		s = at(src, r.x0, r.y0 + i);
		for(int j = 0; j < w; j++)
			d[j] = over(d[j], s[j]);
	}
}

/* where pixel i of n begins in a span of from pixels */
static int
scaled(int i, int n, int from)
{
	return (vlong)i * from / n;
}

/* the average of src's pixels in r, which isn't empty */
static u32
average(Image *src, Rect r)
{
	u64 sa, sr, sg, sb, n;
	u32 v;

	sa = sr = sg = sb = 0;
	for(int y = r.y0; y < r.y1; y++)
		for(int x = r.x0; x < r.x1; x++){
			v = *at(src, x, y);
			sa += v >> 24;
			sr += v >> 16 & 0xff;
			sg += v >> 8 & 0xff;
			sb += v & 0xff;
		}
	n = (u64)(r.x1 - r.x0) * (r.y1 - r.y0);
	return (u32)(sa/n) << 24 | (u32)(sr/n) << 16 | (u32)(sg/n) << 8 | (u32)(sb/n);
}

void
imgscale(Image *dst, Rect dr, Image *src, Rect sr)
{
	Rect c, a;
	int dw, dh, sw, sh;

	sr = rectisect(sr, imgrect(src));
	dw = dr.x1 - dr.x0;
	dh = dr.y1 - dr.y0;
	sw = sr.x1 - sr.x0;
	sh = sr.y1 - sr.y0;
	if(dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
		return;
	c = clipped(dst, dr);
	for(int y = c.y0; y < c.y1; y++){
		a.y0 = sr.y0 + scaled(y - dr.y0, dh, sh);
		a.y1 = sr.y0 + scaled(y - dr.y0 + 1, dh, sh);
		if(a.y1 <= a.y0)
			a.y1 = a.y0 + 1;
		for(int x = c.x0; x < c.x1; x++){
			a.x0 = sr.x0 + scaled(x - dr.x0, dw, sw);
			a.x1 = sr.x0 + scaled(x - dr.x0 + 1, dw, sw);
			if(a.x1 <= a.x0)
				a.x1 = a.x0 + 1;
			*at(dst, x, y) = average(src, a);
		}
	}
}
