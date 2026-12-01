/*
 * gfxtest.c: libgfx on the host, for tools/hosttest.py (gfxcheck.py).
 *
 *	gfxtest png		requests on standard input, each 'd' or 'e', four bytes of length
 *				(little-endian), and the bytes: d a PNG to decode, answered with a status
 *				byte (0, or 1 for an error) and a length and then width and height (four bytes
 *				each) and the pixels, or the error's words; e width, height, a byte of
 *				alpha and pixels to encode, answered with the PNG.
 *	gfxtest draw seed	random drawing, against a plain model of each operation, the images
 *				guarded on every side by the sanitizers and by a margin nothing may touch.
 */
#include <u.h>
#include <libc.h>
#include "gfx.h"
#include "../../lib/libgfx/gfximpl.h"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

enum {
	Margin	= 5,
	W	= 61,
	H	= 47,
	Full	= W + 2*Margin,
	Guard	= 0x5a5a5a5a,
};

static u32 rnd;

static u32
rand32(void)
{
	rnd = rnd * 1664525 + 1013904223;
	return rnd ^ rnd >> 16;
}

static int
range(int lo, int hi)
{
	return lo + (int)(rand32() % (u32)(hi - lo + 1));
}

static uchar *out;
static usize nout, aout;

static int
collect(void *v, void *buf, int n)
{
	USED(v);
	if(nout + n > aout){
		aout = 2 * (nout + n);
		out = realloc(out, aout);
	}
	memcpy(out + nout, buf, n);
	nout += n;
	return n;
}

static void
answer(int status)
{
	uchar h[5];

	h[0] = status;
	for(int i = 0; i < 4; i++)
		h[i+1] = nout >> 8*i;
	fwrite(h, 1, 5, stdout);
	fwrite(out, 1, nout, stdout);
	fflush(stdout);
}

static void
png(void)
{
	char err[ERRMAX];
	uchar h[5], *buf;
	Image *m;
	u32 n, w, ht;

	while(fread(h, 1, 5, stdin) == 5){
		n = h[1] | h[2] << 8 | h[3] << 16 | (u32)h[4] << 24;
		buf = malloc(n ? n : 1);
		if(fread(buf, 1, n, stdin) != n)
			exit(1);
		nout = 0;
		if(h[0] == 'd'){
			m = pngdecode(buf, n);
			if(m != nil){
				w = m->w;
				ht = m->h;
				collect(nil, &w, 4);
				collect(nil, &ht, 4);
				collect(nil, m->pix, m->w * m->h * 4);
			}
		}else{
			memcpy(&w, buf, 4);
			memcpy(&ht, buf + 4, 4);
			m = imgalloc(w, ht);
			m->alpha = buf[8];
			memcpy(m->pix, buf + 9, w * ht * 4);
			if(pngencode(m, collect, nil) < 0){
				imgfree(m);
				m = nil;
			}
		}
		if(m == nil){
			err[0] = 0;
			errstr(err, sizeof err);
			nout = 0;
			collect(nil, err, strlen(err));
		}
		answer(m == nil);
		imgfree(m);
		free(buf);
	}
}

static u32 a[Full * (H + 2*Margin)], b[Full * (H + 2*Margin)];

static int
inside(Image *m, int x, int y)
{
	return x >= 0 && y >= 0 && x < m->w && y < m->h && recthas(m->clip, x, y);
}

static void
set(Image *model, Image *m, int x, int y, u32 c)
{
	if(inside(m, x, y))
		model->pix[y * model->stride + x] = c;
}

static Rect
anyrect(void)
{
	int x, y;

	x = range(-20, W + 10);
	y = range(-20, H + 10);
	return rectat(x, y, range(-3, W), range(-3, H));
}

static void
same(Image *m, Image *model, char *what, int seed, int step)
{
	USED(m);
	USED(model);
	for(int i = 0; i < Full * (H + 2*Margin); i++)
		if(a[i] != b[i]){
			printf("seed %d step %d: %s: differs at %d %d: %08x, not %08x\n", seed, step, what,
				i % Full - Margin, i / Full - Margin, a[i], b[i]);
			exit(1);
		}
}

/* what the shapes must do is looser: stay inside the rectangle, and leave the rest alone */
static void
within(Rect r, u32 c, char *what, int seed, int step)
{
	int x, y;

	for(int i = 0; i < Full * (H + 2*Margin); i++){
		x = i % Full - Margin;
		y = i / Full - Margin;
		if(a[i] != b[i] && (!recthas(r, x, y) || a[i] != c)){
			printf("seed %d step %d: %s: drew %08x at %d %d, outside %d %d %d %d or not %08x\n", seed, step, what, a[i], x, y,
				r.x0, r.y0, r.x1, r.y1, c);
			exit(1);
		}
		b[i] = a[i];
	}
}

static void
draw(int seed)
{
	static u32 tmp[W*H];
	Image *m, *model, *src;
	Point p[6];
	char *what;
	Rect r, s;
	u32 c, v;
	int x, y, n;

	rnd = seed * 7919 + 1;
	for(int i = 0; i < Full * (H + 2*Margin); i++)
		a[i] = Guard;
	m = imgof(a + Margin * Full + Margin, W, H, Full);
	model = imgof(b + Margin * Full + Margin, W, H, Full);
	src = imgalloc(W, H);
	for(int i = 0; i < W*H; i++)
		src->pix[i] = rand32();
	memcpy(b, a, sizeof a);
	for(int step = 0; step < 400; step++){
		m->clip = rand32() % 2 ? rect(0, 0, W, H) : anyrect();
		c = rand32() | 0xff000000;
		r = anyrect();
		x = range(-30, W + 5);
		y = range(-30, H + 5);
		switch(rand32() % 9){
		case 0:
			what = "fill";
			imgfill(m, r, c);
			for(int j = r.y0; j < r.y1; j++)
				for(int i = r.x0; i < r.x1; i++)
					set(model, m, i, j, c);
			break;
		case 1:
			what = "border";
			n = range(1, 4);
			imgborder(m, r, n, c);
			for(int j = r.y0; j < r.y1; j++)
				for(int i = r.x0; i < r.x1; i++)
					if(i < r.x0 + n || j < r.y0 + n || i >= r.x1 - n || j >= r.y1 - n)
						set(model, m, i, j, c);
			break;
		case 2:
			what = "copy";
			imgcopy(m, x, y, src, r);
			for(int j = r.y0; j < r.y1; j++)
				for(int i = r.x0; i < r.x1; i++)
					if(i >= 0 && j >= 0 && i < W && j < H)
						set(model, m, x + i - r.x0, y + j - r.y0, src->pix[j*W + i]);
			break;
		case 3:
			what = "copy within";
			for(int j = 0; j < H; j++)
				for(int i = 0; i < W; i++)
					tmp[j*W + i] = model->pix[j * Full + i];
			imgcopy(m, x, y, m, r);
			for(int j = r.y0; j < r.y1; j++)
				for(int i = r.x0; i < r.x1; i++)
					if(i >= 0 && j >= 0 && i < W && j < H)
						set(model, m, x + i - r.x0, y + j - r.y0, tmp[j*W + i]);
			break;
		case 4:
			what = "over with opaque and clear";
			for(int i = 0; i < W*H; i++)
				src->pix[i] = (src->pix[i] & 0xffffff) | (i % 3 ? 0xff000000 : 0);
			imgover(m, x, y, src, r);
			for(int j = r.y0; j < r.y1; j++)
				for(int i = r.x0; i < r.x1; i++)
					if(i >= 0 && j >= 0 && i < W && j < H && (v = src->pix[j*W + i]) >> 24)
						set(model, m, x + i - r.x0, y + j - r.y0, v);
			for(int i = 0; i < W*H; i++)
				src->pix[i] = rand32();
			break;
		case 5:
			what = "scale";
			s = rectisect(anyrect(), rect(0, 0, W, H));
			imgscale(m, r, src, s);
			n = r.x1 - r.x0;
			if(n > 0 && r.y1 > r.y0 && s.x1 - s.x0 == n && s.y1 - s.y0 == r.y1 - r.y0)
				for(int j = 0; j < r.y1 - r.y0; j++)
					for(int i = 0; i < n; i++)
						set(model, m, r.x0 + i, r.y0 + j, src->pix[(s.y0 + j)*W + s.x0 + i]);
			else{
				/* no model of the average: just where it may draw */
				r = rectempty(s) ? rect(0, 0, 0, 0) : rectisect(rectisect(r, m->clip), rect(0, 0, W, H));
				for(int j = r.y0; j < r.y1; j++)
					for(int i = r.x0; i < r.x1; i++)
						model->pix[j * Full + i] = m->pix[j * Full + i];
			}
			break;
		case 6:
			what = "line";
			p[0] = (Point){x, y};
			p[1] = (Point){range(-30, W + 30), range(-30, H + 30)};
			n = range(0, 6);
			imgline(m, p[0], p[1], n, c);
			if(n < 2 && (inside(m, p[0].x, p[0].y) && m->pix[p[0].y * Full + p[0].x] != c)){
				printf("seed %d step %d: a line doesn't begin where it should\n", seed, step);
				exit(1);
			}
			s = rect(p[0].x < p[1].x ? p[0].x : p[1].x, p[0].y < p[1].y ? p[0].y : p[1].y,
				(p[0].x > p[1].x ? p[0].x : p[1].x) + 1, (p[0].y > p[1].y ? p[0].y : p[1].y) + 1);
			s = rectinset(s, -(n+2));
			within(rectisect(s, m->clip), c, what, seed, step);
			continue;
		case 7:
			what = "ellipse";
			n = range(0, 5);
			imgellipse(m, r, n, c);
			within(rectisect(r, m->clip), c, what, seed, step);
			continue;
		default:
			what = "poly";
			n = range(1, 6);
			for(int i = 0; i < n; i++)
				p[i] = (Point){range(-30, W + 30), range(-30, H + 30)};
			imgpoly(m, p, n, c);
			within(rectisect(rect(-30, -30, W + 30, H + 30), m->clip), c, what, seed, step);
			continue;
		}
		same(m, model, what, seed, step);
	}
	/* a filled ellipse's area, against pi: within a part in fifty for a large one */
	imgfree(src);
	src = imgalloc(401, 301);
	imgellipse(src, imgrect(src), 0, 1);
	n = 0;
	for(int i = 0; i < 401*301; i++)
		n += src->pix[i];
	if(n < 94790 * 98 / 100 || n > 94790 * 102 / 100){
		printf("an ellipse 401 by 301 has an area of %d\n", n);
		exit(1);
	}
	imgfree(src);
	imgfree(m);
	imgfree(model);
}

int
main(int argc, char **argv)
{
#ifdef _WIN32
	_setmode(0, _O_BINARY);
	_setmode(1, _O_BINARY);
#endif
	if(argc == 2 && strcmp(argv[1], "png") == 0)
		png();
	else if(argc == 3 && strcmp(argv[1], "draw") == 0)
		draw(atoi(argv[2]));
	else
		return 1;
	return 0;
}
