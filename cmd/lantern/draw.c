#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>
#include <gfx.h>
#include "dat.h"

/*
 * Composing the screen. scr is the screen as it should be, in ordinary
 * memory; what has changed of it is a list of rectangles (damage), and
 * compose makes each again, from the window that covers all of it up, and
 * then copies it to the framebuffer, so nothing flickers and nothing is
 * read back from video memory. The cursor is drawn last, on scr, over
 * rectangles that are made again wherever it was or is.
 */

typedef struct Cursor Cursor;
struct Cursor {
	int	hx, hy;		/* the point of it */
	char	*rows[16];	/* # the edge, . the middle */
};

static Cursor cursors[] = {
[Curarrow] = {0, 0, {
	"##              ",
	"#.#             ",
	"#..#            ",
	"#...#           ",
	"#....#          ",
	"#.....#         ",
	"#......#        ",
	"#.......#       ",
	"#........#      ",
	"#.....####      ",
	"#..#..#         ",
	"#.# #..#        ",
	"##  #..#        ",
	"     #..#       ",
	"     #..#       ",
	"      ##        ",
}},
[Curcross] = {7, 7, {
	"      ###       ",
	"      #.#       ",
	"      #.#       ",
	"      #.#       ",
	"      #.#       ",
	"      #.#       ",
	"#######.####### ",
	"#......#......# ",
	"#######.####### ",
	"      #.#       ",
	"      #.#       ",
	"      #.#       ",
	"      #.#       ",
	"      #.#       ",
	"      ###       ",
	"                ",
}},
[Curtarget] = {7, 7, {
	"     #####      ",
	"   ##.....##    ",
	"  #..#####..#   ",
	" #.##     ##.#  ",
	" #.#       #.#  ",
	"#.#         #.# ",
	"#.#    #    #.# ",
	"#.#   #.#   #.# ",
	"#.#    #    #.# ",
	"#.#         #.# ",
	" #.#       #.#  ",
	" #.##     ##.#  ",
	"  #..#####..#   ",
	"   ##.....##    ",
	"     #####      ",
	"                ",
}},
};

Rect menurect, outline;
char **menuitems;
int menusel = -1, nmenu;

static Rect dam[Maxdamage];
static int ndam;

static int cur = Curarrow, curx, cury;
static Rect curdrawn;

/* the framebuffer */
static struct {
	uchar	*p;
	int	w, h, stride, bytes;
	int	simple;		/* x8r8g8b8, as scr is */
	int	rs, rn, gs, gn, bs, bn;
	int	ctl;
	int	flush;		/* it must be told */
} fb;

static int
area(Rect r)
{
	return (r.x1 - r.x0) * (r.y1 - r.y0);
}

/* r is to be made again: with another it nearly is, if there is one, or if there are too many with whichever grows least */
void
damage(Rect r)
{
	Rect u;
	int least, at, grow;

	r = rectisect(r, imgrect(scr));
	if(rectempty(r))
		return;
	wakepaint();
	at = -1;
	least = 0;
	for(int i = 0; i < ndam; i++){
		u = rectunion(dam[i], r);
		grow = area(u) - area(dam[i]) - area(r);
		if(at < 0 || grow < least){
			least = grow;
			at = i;
		}
	}
	if(at >= 0 && (least <= 4096 || ndam == Maxdamage)){
		r = rectunion(dam[at], r);
		dam[at] = dam[--ndam];
		damage(r);	/* it may meet others now */
		return;
	}
	dam[ndam++] = r;
}

static int
covers(Rect a, Rect b)
{
	return a.x0 <= b.x0 && a.y0 <= b.y0 && a.x1 >= b.x1 && a.y1 >= b.y1;
}

/* the menus' and the titles' text, drawn at the scale: blocky, but the size the rest is */
void
uitext(Image *m, int x, int y, Font *f, u32 fg, u32 bg, char *s, int max)
{
	Image *t;
	Rect clip;
	int w;

	clip = m->clip;
	m->clip = rectisect(clip, rect(x, y, x + max, y + f->height * scale));
	if(rectempty(m->clip)){
		m->clip = clip;
		return;
	}
	if(scale == 1)
		imgtext(m, x, y, f, fg, s, -1);
	else if((w = fontwidth(f, s, -1)) > 0 && (t = imgalloc(w, f->height)) != nil){
		imgfill(t, imgrect(t), bg);
		imgtext(t, 0, 0, f, fg, s, -1);
		imgscale(m, rectat(x, y, w * scale, f->height * scale), t, imgrect(t));
		imgfree(t);
	}
	m->clip = clip;
}

int
uiwidth(Font *f, char *s)
{
	return fontwidth(f, s, -1) * scale;
}

static void
drawclose(Window *w, u32 c)
{
	Rect b;
	int k;

	b = closebox(w);
	k = 3 * scale;
	imgline(scr, (Point){b.x0 + k, b.y0 + k}, (Point){b.x1 - 1 - k, b.y1 - 1 - k}, 2*scale, c);
	imgline(scr, (Point){b.x1 - 1 - k, b.y0 + k}, (Point){b.x0 + k, b.y1 - 1 - k}, 2*scale, c);
}

static void
drawwin(Window *w)
{
	Rect r, in, t;
	u32 c, ct;
	int x, n;

	r = w->r;
	in = inside(w);
	if(!w->dock){
		c = w == current ? Ccur : Cother;
		ct = w == current ? Ccurtext : w->attention ? Cattn : Cothertext;
		t = rect(r.x0, r.y0, r.x1, in.y0);
		imgfill(scr, t, c);
		imgfill(scr, rect(r.x0, in.y0, in.x0, r.y1), c);
		imgfill(scr, rect(in.x1, in.y0, r.x1, r.y1), c);
		imgfill(scr, rect(in.x0, in.y1, in.x1, r.y1), c);
		x = r.x0 + Border + 4*scale;
		uitext(scr, x, r.y0 + (Border + Title - titlefont->height * scale)/2, titlefont, ct, c, w->label, closebox(w).x0 - 4*scale - x);
		drawclose(w, ct);
	}
	x = in.x1 - in.x0;
	n = in.y1 - in.y0;
	if(w->img == nil || w->img->w < x || w->img->h < n)
		imgfill(scr, in, Cbg);
	if(w->img != nil)
		imgcopy(scr, in.x0, in.y0, w->img, rect(0, 0, x, n));
}

static void
drawmenu(void)
{
	int y, h;

	imgfill(scr, menurect, Cmenu);
	imgborder(scr, menurect, 2*scale, Ccur);
	h = (uifont->height + 4) * scale;
	for(int i = 0; i < nmenu; i++){
		y = menurect.y0 + 4*scale + i * h;
		if(i == menusel)
			imgfill(scr, rect(menurect.x0 + 2*scale, y, menurect.x1 - 2*scale, y + h), Cmenusel);
		uitext(scr, menurect.x0 + 10*scale, y + 2*scale, uifont, i == menusel ? Ccurtext : Cfg, i == menusel ? Cmenusel : Cmenu,
			menuitems[i], menurect.x1 - menurect.x0);
	}
}

static Rect
currect(void)
{
	return rectat(curx - cursors[cur].hx * scale, cury - cursors[cur].hy * scale, 16 * scale, 16 * scale);
}

static void
drawcursor(void)
{
	Rect r;
	char *s;

	r = currect();
	for(int y = 0; y < 16; y++){
		s = cursors[cur].rows[y];
		for(int x = 0; x < 16; x++)
			if(s[x] != ' ')
				imgfill(scr, rectat(r.x0 + x*scale, r.y0 + y*scale, scale, scale), s[x] == '#' ? Cbg : Cfg);
	}
	curdrawn = r;
}

static void
makerect(Rect r)
{
	int i;

	scr->clip = r;
	for(i = nstack-1; i >= 0; i--)
		if(!stack[i]->hidden && covers(stack[i]->r, r))
			break;
	if(i < 0)
		imgfill(scr, r, Cdesk);
	for(i = i < 0 ? 0 : i; i < nstack; i++)
		if(!stack[i]->hidden && !rectempty(rectisect(stack[i]->r, r)))
			drawwin(stack[i]);
	if(!rectempty(outline))
		imgborder(scr, outline, 2, Coutline);
	if(!rectempty(menurect))
		drawmenu();
	drawcursor();
	scr->clip = imgrect(scr);
}

/* eight bits of a colour as n */
static u32
bits(u32 v, int n)
{
	return n <= 8 ? v >> (8 - n) : v << (n - 8);
}

static void
tofb(Rect r)
{
	u32 *s, *d, v;
	uchar *p;
	int w;

	w = r.x1 - r.x0;
	for(int y = r.y0; y < r.y1; y++){
		s = scr->pix + (vlong)y * scr->stride + r.x0;
		p = fb.p + (vlong)y * fb.stride + r.x0 * fb.bytes;
		if(fb.simple){
			d = (u32*)p;
			for(int i = 0; i < w; i++)
				d[i] = s[i];
			continue;
		}
		for(int i = 0; i < w; i++){
			v = bits(s[i] >> 16 & 0xff, fb.rn) << fb.rs | bits(s[i] >> 8 & 0xff, fb.gn) << fb.gs | bits(s[i] & 0xff, fb.bn) << fb.bs;
			for(int k = 0; k < fb.bytes; k++)
				*p++ = v >> 8*k;
		}
	}
	if(fb.flush)
		fprint(fb.ctl, "flush %d %d %d %d", r.x0, r.y0, w, r.y1 - r.y0);
}

int
compose(void)
{
	Rect d[Maxdamage], c;
	int n, touched;

	/* the cursor goes with what's under it: where it was, and where it is */
	c = currect();
	touched = memcmp(&c, &curdrawn, sizeof c) != 0;
	if(touched){
		damage(curdrawn);
		damage(c);
	}
	n = ndam;
	memmove(d, dam, n * sizeof d[0]);
	ndam = 0;
	for(int i = 0; i < n; i++)
		makerect(d[i]);
	for(int i = 0; i < n; i++)
		tofb(d[i]);
	return n > 0;
}

void
setcursor(int c)
{
	if(c == cur)
		return;
	damage(curdrawn);
	cur = c;
	damage(currect());
}

void
movecursor(int x, int y)
{
	if(x == curx && y == cury)
		return;
	curx = x;
	cury = y;
	wakepaint();
}

/* x8r8g8b8 and the like, from the top bit down */
static int
format(char *s, int bpp)
{
	int top, n, c;

	top = bpp;
	while(*s != 0){
		c = *s++;
		n = strtol(s, &s, 10);
		if(n <= 0 || n > top)
			return 0;
		top -= n;
		if(c == 'r'){
			fb.rs = top;
			fb.rn = n;
		}else if(c == 'g'){
			fb.gs = top;
			fb.gn = n;
		}else if(c == 'b'){
			fb.bs = top;
			fb.bn = n;
		}
	}
	return fb.rn > 0 && fb.gn > 0 && fb.bn > 0;
}

void
drawinit(void)
{
	char buf[512], *l[16], *f[8];
	long n;
	int nl, nf;

	if((fb.ctl = open("/dev/fbctl", ORDWR)) < 0)
		sysfatal("/dev/fbctl: %r");
	n = read(fb.ctl, buf, sizeof buf - 1);
	if(n <= 0)
		sysfatal("/dev/fbctl: %r");
	buf[n] = 0;
	nl = getfields(buf, l, nelem(l), 1, "\n");
	for(int i = 0; i < nl; i++){
		nf = tokenize(l[i], f, nelem(f));
		if(nf == 5 && strcmp(f[0], "mode") == 0){
			fb.w = atoi(f[1]);
			fb.h = atoi(f[2]);
			fb.bytes = atoi(f[3]) / 8;
			fb.simple = strcmp(f[4], "x8r8g8b8") == 0;
			if(!format(f[4], fb.bytes * 8))
				sysfatal("/dev/fbctl: a format that makes no sense: %s", f[4]);
		}else if(nf == 2 && strcmp(f[0], "stride") == 0)
			fb.stride = atoi(f[1]);
		else if(nf >= 3 && strcmp(f[0], "#") == 0 && strcmp(f[1], "driver") == 0)
			fb.flush = strncmp(f[2], "virtio-gpu", 10) == 0;
	}
	if(fb.w <= 0 || fb.h <= 0 || fb.stride <= 0)
		sysfatal("no screen");
	if((fb.p = segattach(0, "fb", nil, 0)) == nil)
		sysfatal("the screen: %r");
	if((scr = imgalloc(fb.w, fb.h)) == nil)
		sysfatal("out of memory");
	damage(imgrect(scr));
}
