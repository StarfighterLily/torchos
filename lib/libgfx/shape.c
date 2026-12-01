#include <u.h>
#include <libc.h>
#include "gfx.h"

/*
 * Lines, ellipses and polygons, not anti-aliased. Each is made of
 * horizontal runs, which imgfill clips.
 */

static void
run(Image *m, int x0, int x1, int y, u32 c)
{
	imgfill(m, rect(x0, y, x1, y + 1), c);
}

/* the whole square root */
static vlong
isqrt(vlong v)
{
	vlong r, t;

	r = 0;
	for(vlong b = 1LL << 62; b > 0; b >>= 2){
		t = r + b;
		r >>= 1;
		if(v >= t){
			v -= t;
			r += b;
		}
	}
	return r;
}

void
imgpoly(Image *m, Point *p, int n, u32 c)
{
	Point a, b;
	int *xs, k, t, y0, y1;

	if(n < 3 || (xs = malloc(n * sizeof *xs)) == nil)
		return;
	y0 = y1 = p[0].y;
	for(int i = 1; i < n; i++){
		if(p[i].y < y0)
			y0 = p[i].y;
		if(p[i].y > y1)
			y1 = p[i].y;
	}
	if(y0 < m->clip.y0)
		y0 = m->clip.y0;
	if(y1 > m->clip.y1)
		y1 = m->clip.y1;
	for(int y = y0; y < y1; y++){
		/* where the sides cross the middle of the row, in order */
		k = 0;
		for(int i = 0; i < n; i++){
			a = p[i];
			b = p[(i+1) % n];
			if((a.y <= y) == (b.y <= y))
				continue;
			t = a.x + (int)(((vlong)(b.x - a.x) * (2*(y - a.y) + 1)) / (2*(b.y - a.y)));
			xs[k++] = t;
			for(int j = k-1; j > 0 && xs[j-1] > xs[j]; j--){
				t = xs[j];
				xs[j] = xs[j-1];
				xs[j-1] = t;
			}
		}
		for(int i = 0; i + 1 < k; i += 2)
			run(m, xs[i], xs[i+1], y, c);
	}
	free(xs);
}

static void
thin(Image *m, Point a, Point b, u32 c)
{
	int dx, dy, sx, sy, e, e2;

	dx = b.x > a.x ? b.x - a.x : a.x - b.x;
	dy = b.y > a.y ? a.y - b.y : b.y - a.y;
	sx = a.x < b.x ? 1 : -1;
	sy = a.y < b.y ? 1 : -1;
	e = dx + dy;
	for(;;){
		run(m, a.x, a.x + 1, a.y, c);
		if(a.x == b.x && a.y == b.y)
			return;
		e2 = 2*e;
		if(e2 >= dy){
			e += dy;
			a.x += sx;
		}
		if(e2 <= dx){
			e += dx;
			a.y += sy;
		}
	}
}

/* a line wider than a pixel is a rectangle along it, with round ends */
void
imgline(Image *m, Point a, Point b, int wide, u32 c)
{
	Point p[4];
	vlong dx, dy, len, ox, oy;

	if(wide <= 1){
		thin(m, a, b, c);
		return;
	}
	dx = b.x - a.x;
	dy = b.y - a.y;
	len = isqrt((dx*dx + dy*dy) << 16);	/* with eight bits after the point */
	if(len > 0){
		ox = (-dy * wide * 128 + (dy > 0 ? -len/2 : len/2)) / len;
		oy = (dx * wide * 128 + (dx < 0 ? -len/2 : len/2)) / len;
		p[0] = (Point){a.x + ox, a.y + oy};
		p[1] = (Point){b.x + ox, b.y + oy};
		p[2] = (Point){b.x - ox, b.y - oy};
		p[3] = (Point){a.x - ox, a.y - oy};
		imgpoly(m, p, 4, c);
	}
	imgellipse(m, rectat(a.x - wide/2, a.y - wide/2, wide, wide), 0, c);
	imgellipse(m, rectat(b.x - wide/2, b.y - wide/2, wide, wide), 0, c);
}

/* half the width, at row i of h, of the ellipse w by h: in half pixels, so that the middle may be between two */
static int
half(int i, int w, int h)
{
	vlong y, s;

	if(i < 0 || i >= h || w <= 0)
		return -1;
	y = 2*i + 1 - h;
	s = (vlong)h*h - y*y;
	return s < 0 ? -1 : (int)(isqrt(s * w * w) / h);
}

void
imgellipse(Image *m, Rect r, int wide, u32 c)
{
	int w, h, o, in;

	w = r.x1 - r.x0;
	h = r.y1 - r.y0;
	if(w <= 0 || h <= 0)
		return;
	for(int i = 0; i < h; i++){
		if(r.y0 + i < m->clip.y0 || r.y0 + i >= m->clip.y1)
			continue;
		o = half(i, w, h);
		if(o < 0)
			continue;
		in = wide > 0 ? half(i - wide, w - 2*wide, h - 2*wide) : -1;
		if(in < 0)
			run(m, r.x0 + (w - o)/2, r.x0 + (w + o + 1)/2, r.y0 + i, c);
		else{
			run(m, r.x0 + (w - o)/2, r.x0 + (w - in)/2, r.y0 + i, c);
			run(m, r.x0 + (w + in + 1)/2, r.x0 + (w + o + 1)/2, r.y0 + i, c);
		}
	}
}
