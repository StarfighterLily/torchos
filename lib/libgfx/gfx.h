/*
 * gfx.h: drawing (docs/graphics.md, "libgfx and fonts"). An Image is
 * pixels in memory, each a u32 0xAARRGGBB; a window's pixels, which it
 * shares with Lantern, are one too. Colours are written the same way: the
 * alpha (0xff opaque) matters only to what blends (imgblend, imgover).
 * Everything drawn is clipped to the Image, and to its clip.
 *
 * Images and fonts come and go with imgalloc, fontopen and the like, which
 * return nil with the error string set if they can't.
 */

typedef struct Point Point;
typedef struct Rect Rect;
typedef struct Image Image;
typedef struct Font Font;
typedef struct Glyph Glyph;

struct Point {
	int	x, y;
};

struct Rect {			/* from x0, y0 up to but not x1, y1 */
	int	x0, y0, x1, y1;
};

struct Image {
	u32	*pix;
	int	w, h;
	int	stride;		/* pixels from one row to the next */
	Rect	clip;
	int	alpha;		/* some pixel isn't opaque (what pngread found) */
	int	own;		/* pix goes with it */
};

Rect	rect(int x0, int y0, int x1, int y1);
Rect	rectat(int x, int y, int w, int h);
int	rectempty(Rect);
int	recthas(Rect, int x, int y);
Rect	rectisect(Rect, Rect);	/* empty ones are 0 0 0 0 */
Rect	rectunion(Rect, Rect);	/* the least that holds both */
Rect	rectinset(Rect, int n);

enum {
	Imgmax	= 32767,	/* no image is wider or higher */
};
Image*	imgalloc(int w, int h);	/* pixels 0 */
Image*	imgof(u32 *pix, int w, int h, int stride);
void	imgfree(Image*);
Rect	imgrect(Image*);

void	imgfill(Image*, Rect, u32 c);
void	imgblend(Image*, Rect, u32 c);		/* c over what's there */
void	imgborder(Image*, Rect, int n, u32 c);	/* n pixels wide, inside the rectangle */
void	imgline(Image*, Point, Point, int wide, u32 c);
void	imgellipse(Image*, Rect, int wide, u32 c);	/* the one that fits the rectangle: filled if wide is 0 */
void	imgpoly(Image*, Point*, int n, u32 c);	/* filled, even-odd */
void	imgcopy(Image *dst, int x, int y, Image *src, Rect r);	/* src may be dst */
void	imgover(Image *dst, int x, int y, Image *src, Rect r);	/* by src's alpha */
void	imgscale(Image *dst, Rect dr, Image *src, Rect sr);	/* averaged as it shrinks, pixels repeated as it grows */

/* a font: font(6) */
struct Glyph {
	uchar	*bits;		/* its ink: height rows of (bw+7)/8 bytes, the top bit leftmost */
	short	bw;
	short	left;		/* where the ink begins, from where the glyph does */
	short	w;		/* how far to move after it; 0: there's no such glyph */
};
typedef struct Range Range;
struct Font {
	int	height;
	int	ascent;
	int	width;		/* the widest ASCII glyph's: every one's, in a font of one width */
	Glyph	**page;		/* by rune>>8: 256 glyphs, read when the first is wanted */
	Range	*range;		/* the font file's lines */
	int	nrange;
	Glyph	missing;	/* a box */
};
Font*	fontopen(char *file);	/* nil: the default, /lib/font/spleen/8x16.font */
void	fontfree(Font*);
Glyph*	fontglyph(Font*, Rune);
int	fontwidth(Font*, char*, int n);	/* of n bytes of text; -1 for all of it */
int	imgtext(Image*, int x, int y, Font*, u32 c, char*, int n);	/* y is the top; where it got to */
void	imgcell(Image*, int x, int y, Font*, Rune, u32 fg, u32 bg);	/* a glyph and what's behind it, the width of the font's (or the glyph's, if it's wider) */

/* files */
Image*	pngread(int fd);
int	pngwrite(int fd, Image*);	/* RGB, or with alpha if the image has any; 0, or -1 */
Image*	imgread(int fd);		/* a PNG, or Plan 9's uncompressed image */
int	imgwrite(int fd, Image*);	/* Plan 9's, x8r8g8b8 */

/* a graphical program's window, under Lantern (lantern(1)) */
typedef struct Win Win;
typedef struct Event Event;

enum {
	Ekey	= 1,		/* a key went down, as a character or a K... below; or up */
	Emouse,
	Eresize,		/* w->img is another image: draw it all */
	Egone,			/* deleted: there will be nothing more */
	Ewake,			/* winwake was called */
};

/* keys that aren't characters: the console's (cons(3)) */
enum {
	KF	= 0xF000,	/* F1 is KF|1 */
	Khome	= KF|0x20,
	Kend,
	Kup,
	Kdown,
	Kleft,
	Kright,
	Kpgup,
	Kpgdown,
	Kins,
	Kdel	= 0x7f,
	Kesc	= 0x1b,
};

struct Event {
	int	type;
	Rune	key;
	int	down;
	char	name[16];	/* the key's */
	int	x, y;		/* in the window */
	int	buttons;	/* 1 left, 2 middle, 4 right, 8 and 16 the wheel */
	u32	msec;
};

struct Win {
	Image	*img;
	int	w, h;
	int	ctl, image, kbd, mouse, wait;	/* fds */
	void	*aux;		/* the library's */
};

Win*	winopen(char *label, int w, int h);	/* w and h 0: the size it is */
void	winflush(Win*, Rect);			/* show what's been drawn there */
int	winevent(Win*, Event*, long ms);	/* 1, or 0 if ms went by first; -1 waits for ever */
void	winsize(Win*, int w, int h);		/* ask to be; an Eresize follows */
void	winwake(Win*);				/* an Ewake for winevent: from a process sharing the memory, reading something else */
void	winclose(Win*);

/* kbd's lines (cons(3)) as keys: the modifiers are kept in *mods, as bits */
enum {
	Mshift	= 1,
	Mctl	= 2,
	Malt	= 4,
	Msuper	= 8,
};
int	kbdline(char *line, int *mods, Event*);	/* 1 if it's a key that isn't a modifier: ev->key is 0 if it has no character */
