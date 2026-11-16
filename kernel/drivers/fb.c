#include "u.h"
#include "lib.h"
#include "port.h"

/*
 * The framebuffer console: text drawn with a bitmap font on whatever
 * linear framebuffer the boot path found (docs/graphics.md, "The console").
 * UTF-8 in, one font cell per rune; a rune the font lacks shows as a box.
 *
 * Scrolling copies within the framebuffer, which reads video memory and is
 * slow on real hardware. N2's console keeps the text in ordinary memory
 * (it needs it for scrollback anyway) and repaints from that instead.
 */

enum {
	Bg	= 0x14110f,	/* soot */
	Fg	= 0xe8dccb,	/* ash */
	Tab	= 8,
	Runeerror = 0xfffd,
};

static struct {
	Fbinfo	*fb;
	Font	*font;
	int	cols, rows;
	int	x, y;		/* the cursor, in cells */
	u32	fg, bg;		/* as pixels in the framebuffer's format */
	Rune	rune;		/* UTF-8 decoding: the rune so far */
	int	more;		/* and how many bytes it still needs */
} c;

/* an 0xRRGGBB colour as a pixel in the framebuffer's format */
static u32
pixel(Fbinfo *fb, u32 rgb)
{
	u32 r, g, b;

	r = (rgb >> 16 & 0xff) >> (8 - fb->rsize);
	g = (rgb >> 8 & 0xff) >> (8 - fb->gsize);
	b = (rgb & 0xff) >> (8 - fb->bsize);
	return r << fb->rshift | g << fb->gshift | b << fb->bshift;
}

static void
setpixel(uchar *p, u32 v, int bytes)
{
	if(bytes == 4)
		*(u32*)p = v;
	else
		for(int i = 0; i < bytes; i++)
			p[i] = v >> (8*i);
}

static void
fill(int x, int y, int w, int h, u32 v)
{
	int bytes;
	uchar *row;

	bytes = c.fb->bpp / 8;
	for(int j = 0; j < h; j++){
		row = (uchar*)c.fb->va + (usize)(y+j)*c.fb->stride + (usize)x*bytes;
		for(int i = 0; i < w; i++)
			setpixel(row + i*bytes, v, bytes);
	}
}

static const uchar*
glyph(Font *f, Rune r)
{
	int lo, hi, mid;

	lo = 0;
	hi = f->nglyph - 1;
	while(lo <= hi){
		mid = (lo + hi) / 2;
		if(f->runes[mid] == r)
			return f->bits + (usize)mid * f->height * ((f->width + 7) / 8);
		if(f->runes[mid] < r)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return nil;
}

static void
drawrune(int cx, int cy, Rune r)
{
	Font *f;
	const uchar *g;
	int bytes, rowbytes, x0, y0;
	uchar *row;

	f = c.font;
	x0 = cx * f->width;
	y0 = cy * f->height;
	g = glyph(f, r);
	if(g == nil){
		/* a box: the rune is real, the font just hasn't got it */
		fill(x0, y0, f->width, f->height, c.bg);
		fill(x0+1, y0+2, f->width-2, f->height-4, c.fg);
		fill(x0+2, y0+3, f->width-4, f->height-6, c.bg);
		return;
	}
	bytes = c.fb->bpp / 8;
	rowbytes = (f->width + 7) / 8;
	for(int j = 0; j < f->height; j++){
		row = (uchar*)c.fb->va + (usize)(y0+j)*c.fb->stride + (usize)x0*bytes;
		for(int i = 0; i < f->width; i++)
			setpixel(row + i*bytes, (g[j*rowbytes + i/8] & (0x80 >> (i%8))) ? c.fg : c.bg, bytes);
	}
}

static void
newline(void)
{
	Fbinfo *fb;
	usize line;

	c.x = 0;
	if(c.y < c.rows-1){
		c.y++;
		return;
	}
	fb = c.fb;
	line = (usize)c.font->height * fb->stride;
	memmove(fb->va, (uchar*)fb->va + line, line * (c.rows-1));
	fill(0, (c.rows-1) * c.font->height, fb->width, c.font->height, c.bg);
}

static void
putrune(Rune r)
{
	switch(r){
	case '\n':
		newline();
		return;
	case '\r':
		c.x = 0;
		return;
	case '\t':
		do
			putrune(' ');
		while(c.x % Tab != 0);
		return;
	case '\b':
		if(c.x > 0)
			c.x--;
		return;
	}
	if(c.x >= c.cols)
		newline();
	drawrune(c.x, c.y, r);
	c.x++;
}

/* one byte of UTF-8; a malformed sequence shows as U+FFFD and decoding starts again */
static void
putbyte(uchar b)
{
	if(c.more > 0){
		if((b & 0xc0) == 0x80){
			c.rune = c.rune << 6 | (b & 0x3f);
			if(--c.more == 0)
				putrune(c.rune);
			return;
		}
		c.more = 0;
		putrune(Runeerror);
	}
	if(b < 0x80)
		putrune(b);
	else if((b & 0xe0) == 0xc0){
		c.rune = b & 0x1f;
		c.more = 1;
	}else if((b & 0xf0) == 0xe0){
		c.rune = b & 0x0f;
		c.more = 2;
	}else if((b & 0xf8) == 0xf0){
		c.rune = b & 0x07;
		c.more = 3;
	}else
		putrune(Runeerror);
}

static void
fbputs(char *s, int n)
{
	for(int i = 0; i < n; i++)
		putbyte(s[i]);
}

void
fbconsinit(Fbinfo *fb)
{
	if(fb->va == nil || (fb->bpp != 32 && fb->bpp != 24 && fb->bpp != 16))
		return;
	c.fb = fb;
	c.font = fb->width >= 2000 ? &font16x32 : &font8x16;
	c.cols = fb->width / c.font->width;
	c.rows = fb->height / c.font->height;
	if(c.cols < 1 || c.rows < 1)
		return;
	c.fg = pixel(fb, Fg);
	c.bg = pixel(fb, Bg);
	fill(0, 0, fb->width, fb->height, c.bg);
	consadd(fbputs);
}
