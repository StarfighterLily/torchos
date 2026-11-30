#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * The framebuffer console: text drawn with a bitmap font on whatever
 * linear framebuffer the boot path found (docs/graphics.md, "The kernel's
 * console"). UTF-8 in, one font cell per rune; a rune the font lacks shows
 * as a box.
 *
 * It starts, before there is memory to allocate, by drawing each rune
 * where it lands and scrolling by copying within the framebuffer. Once
 * there is a heap (fbconsinit2) the text itself is kept: the last Nlines
 * lines, in ordinary memory. The screen is then only a view of some rows
 * of it, brought up to date by drawing the cells that differ from what the
 * screen already shows. Scrolling, and looking back with Shift+PageUp, are
 * the same repaint, and nothing reads video memory, which is slow on real
 * hardware.
 *
 * The paint comes later than the write (consflush): a write marks the
 * text changed, the tick makes a change due, and the idle loop paints it a
 * row at a time with interrupts on in between; or, if the machine is too
 * busy to be idle for Overdue ticks, a process on its way back to user
 * mode does. So a burst of writes costs one paint, and a slow screen
 * doesn't stop the clock: in QEMU, some runs take a slow path
 * on every store to the framebuffer, and a whole screen took 2.4 s instead
 * of 22 ms (docs/log.md, 2026-11-23).
 */

enum {
	Bg	= 0x14110f,	/* soot */
	Fg	= 0xe8dccb,	/* ash */
	Tab	= 8,
	Runeerror = 0xfffd,

	Nlines	= 2000,		/* of scrollback */
	Overdue	= 5,		/* ticks a change waits for the idle loop before a process paints it */
};

#define Cursor	0x80000000U	/* in a cell of shown: drawn as the cursor */

static struct {
	Fbinfo	*fb;
	Font	*font;
	int	cols, rows;
	int	x, y;		/* the cursor: its column, and its row (of the screen at first; of the text once it's kept) */
	u32	fg, bg;		/* as pixels in the framebuffer's format */
	Rune	rune;		/* UTF-8 decoding: the rune so far */
	int	more;		/* and how many bytes it still needs */

	Rune	*text;		/* Nlines rows of cols runes, a ring: row 0 is at top; 0 is an empty cell */
	int	top;
	int	count;		/* rows in use */
	int	scroll;		/* how many rows back from the newest the screen is looking */
	Rune	*shown;		/* what each cell of the screen shows */
	int	dirty;		/* the text has changed since the last paint */
	int	age;		/* ticks the text has been changed and not painted */
	int	sync;		/* paint at each write: after a panic, and at the end */
} c;

/* eight bits of a colour as the framebuffer's `size` bits of it: fewer on old screens, ten on some new ones */
static u32
scale(u32 v, int size)
{
	return size <= 8 ? v >> (8 - size) : v << (size - 8);
}

/* an 0xRRGGBB colour as a pixel in the framebuffer's format */
static u32
pixel(Fbinfo *fb, u32 rgb)
{
	return scale(rgb >> 16 & 0xff, fb->rsize) << fb->rshift | scale(rgb >> 8 & 0xff, fb->gsize) << fb->gshift
		| scale(rgb & 0xff, fb->bsize) << fb->bshift;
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

/* draw r in the cell at column cx, row cy of the screen; the cursor is a cell with its colours exchanged */
static void
drawrune(int cx, int cy, Rune r, int cursor)
{
	Font *f;
	const uchar *g;
	int bytes, rowbytes, x0, y0;
	uchar *row;
	u32 fg, bg;

	f = c.font;
	fg = cursor ? c.bg : c.fg;
	bg = cursor ? c.fg : c.bg;
	x0 = cx * f->width;
	y0 = cy * f->height;
	g = glyph(f, r);
	if(g == nil){
		/* a box: the rune is real, the font just hasn't got it */
		fill(x0, y0, f->width, f->height, bg);
		fill(x0+1, y0+2, f->width-2, f->height-4, fg);
		fill(x0+2, y0+3, f->width-4, f->height-6, bg);
		return;
	}
	bytes = c.fb->bpp / 8;
	rowbytes = (f->width + 7) / 8;
	for(int j = 0; j < f->height; j++){
		row = (uchar*)c.fb->va + (usize)(y0+j)*c.fb->stride + (usize)x0*bytes;
		for(int i = 0; i < f->width; i++)
			setpixel(row + i*bytes, (g[j*rowbytes + i/8] & (0x80 >> (i%8))) ? fg : bg, bytes);
	}
}

static Rune*
line(int i)
{
	return c.text + (usize)((c.top + i) % Nlines) * c.cols;
}

/* make row r of the screen show its row of the text, and the cursor if it's there */
static void
paintrow(int r)
{
	Rune *l, *s, want;
	int base, cx;

	base = c.count > c.rows ? c.count - c.rows : 0;
	base -= c.scroll;
	cx = c.x < c.cols ? c.x : c.cols - 1;
	s = c.shown + (usize)r * c.cols;
	l = base + r < c.count ? line(base + r) : nil;
	for(int i = 0; i < c.cols; i++, s++){
		want = l != nil && l[i] != 0 ? l[i] : ' ';
		if(base + r == c.y && i == cx)
			want |= Cursor;
		if(*s != want){
			drawrune(i, r, want & ~Cursor, want & Cursor);
			*s = want;
		}
	}
}

static void
paint(void)
{
	for(int r = 0; r < c.rows; r++)
		paintrow(r);
}

static void
newline(void)
{
	Fbinfo *fb;
	usize size;

	c.x = 0;
	if(c.text != nil){
		if(++c.y < c.count)
			return;
		if(c.count < Nlines)
			c.count++;
		else{
			/* the oldest line goes */
			c.top = (c.top + 1) % Nlines;
			c.y--;
		}
		memset(line(c.y), 0, c.cols * sizeof(Rune));
		return;
	}
	if(c.y < c.rows-1){
		c.y++;
		return;
	}
	fb = c.fb;
	size = (usize)c.font->height * fb->stride;
	memmove(fb->va, (uchar*)fb->va + size, size * (c.rows-1));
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
		/* to the next stop, or the edge: the line discipline counts a tab at the edge the same way */
		do
			putrune(' ');
		while(c.x % Tab != 0 && c.x < c.cols);
		return;
	case '\b':
		/* at the left edge, back onto the end of the row above: a long line being edited wraps */
		if(c.x > 0)
			c.x--;
		else if(c.y > 0){
			c.y--;
			c.x = c.cols - 1;
		}
		return;
	}
	if(c.x >= c.cols)
		newline();
	if(c.text != nil)
		line(c.y)[c.x] = r;
	else
		drawrune(c.x, c.y, r, 0);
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

/*
 * A change waits to be painted, so a program writing a line at a time
 * costs a paint a tick rather than one a line: once the screen has
 * scrolled, each paint redraws most of it. Until the clock runs, and once
 * a panic or the end has said sync, it's painted at once.
 */
static void
changed(void)
{
	if(c.sync || ticks == 0)
		paint();
	else
		c.dirty = 1;
}

/*
 * Cpaint: called with interrupts on, by a process or the idle loop. Each
 * row is painted holding the console's lock, since an interrupt handler or
 * another CPU may print; one that does sets dirty again, and the next tick
 * has it painted. Between
 * rows, a process lets any other that's ready run first, and the idle
 * loop stops: a slow screen slows the one painting, not everything.
 */
static void
fbflush(int how)
{
	int s;

	if(c.text == nil)
		return;
	switch(how){
	case Ctick:
		if(!c.dirty)
			break;
		if(++c.age >= Overdue)
			consdue = Cpaintnow;
		else if(consdue == 0)
			consdue = Cpaintidle;
		break;
	case Cpaint:
		if(__atomic_exchange_n(&conspainting, 1, __ATOMIC_ACQUIRE))
			break;		/* another CPU is */
		consdue = 0;
		c.dirty = 0;
		c.age = 0;
		for(int r = 0; r < c.rows; r++){
			s = conslock();
			paintrow(r);
			consunlock(s);
			if(!anyready())
				continue;
			if(up == nil){
				/* the idle loop: run what's ready; the rest is painted the next time */
				c.dirty = 1;
				consdue = Cpaintidle;
				break;
			}
			yield();
		}
		__atomic_store_n(&conspainting, 0, __ATOMIC_RELEASE);
		break;
	case Csync:
		c.sync = 1;
		s = conslock();
		paint();
		consunlock(s);
		break;
	}
}

static void
fbputs(char *s, int n)
{
	for(int i = 0; i < n; i++)
		putbyte(s[i]);
	if(c.text != nil){
		/* new output brings the view back to it */
		c.scroll = 0;
		changed();
	}
}

/* the keyboard layer's Shift+PageUp and PageDown: half a screen back or forward; 0 is back to the newest */
static void
fbscroll(int dir)
{
	int max;

	max = c.count > c.rows ? c.count - c.rows : 0;
	c.scroll = dir == 0 ? 0 : c.scroll - dir * (c.rows / 2);
	if(c.scroll > max)
		c.scroll = max;
	if(c.scroll < 0)
		c.scroll = 0;
	changed();
}

void
fbsize(int *w, int *h)
{
	*w = c.fb != nil ? c.fb->width : 0;
	*h = c.fb != nil ? c.fb->height : 0;
}

void
fbconsinit(Fbinfo *fb)
{
	if(fb->va == nil || (fb->bpp != 32 && fb->bpp != 24 && fb->bpp != 16))
		return;
	if(fb->rsize < 1 || fb->gsize < 1 || fb->bsize < 1 || fb->rsize > 16 || fb->gsize > 16 || fb->bsize > 16)
		return;
	c.font = fb->width >= 2000 ? &font16x32 : &font8x16;
	c.cols = fb->width / c.font->width;
	c.rows = fb->height / c.font->height;
	if(c.cols < 1 || c.rows < 1)
		return;
	c.fb = fb;
	c.fg = pixel(fb, Fg);
	c.bg = pixel(fb, Bg);
	fill(0, 0, fb->width, fb->height, c.bg);
	consadd(fbputs);
}

/*
 * With a heap: keep the text from here on. What was printed so far is
 * put through again from kmesg, so the scrollback starts at the banner.
 */
void
fbconsinit2(void)
{
	char buf[128];
	Rune *text, *shown;
	usize ncell;
	long n;

	if(c.fb == nil)
		return;
	ncell = (usize)c.rows * c.cols;
	text = malloc((usize)Nlines * c.cols * sizeof(Rune));
	shown = malloc(ncell * sizeof(Rune));
	if(text == nil || shown == nil){
		free(text);
		free(shown);
		print("torch: fb: no memory for scrollback\n");
		return;
	}
	memset(shown, 0xff, ncell * sizeof(Rune));	/* nothing a cell could want: everything is drawn once */
	c.shown = shown;
	c.text = text;
	c.count = 1;
	c.x = c.y = 0;
	c.more = 0;
	for(u64 off = 0; (n = kmesgread(buf, sizeof buf, off)) > 0; off += n)
		for(long i = 0; i < n; i++)
			putbyte(buf[i]);
	paint();
	consscrollfn = fbscroll;
	consflushfn = fbflush;
}
