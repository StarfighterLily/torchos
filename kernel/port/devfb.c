#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #v, the screen (docs/graphics.md, "The framebuffer, #v"): fb, its pixels
 * as they lie in memory; fbctl, what they mean and what can be changed; and
 * segattach's class fb, the same memory in a program's address space.
 *
 * One program has the screen at a time: from opening fb to write it, or
 * attaching it, until it's closed or detached (or the program ends) the
 * console draws nothing, and then it draws itself again. What anyone may do
 * meanwhile is read it, which is how screenshot works. While it's attached
 * its mode can't be changed: the memory under the segment would be another
 * picture's, or nobody's.
 *
 * It's the framebuffer the boot path left (drivers/fb.c's, screen), unless
 * a driver that can do more has taken it: change modes, blank it, or, if
 * it's a display that doesn't look at memory by itself, be told what to
 * show.
 */

enum {
	Qdir,
	Qfb,
	Qfbctl,
	Qbacklight,

	Ctlmax	= 256,
	Maxside	= 16384,	/* no mode is wider or higher */
};

static Dirtab fbdir[] = {
	{".",		{Qdir, 0, QTDIR},	0,	DMDIR|0555},
	{"fb",		{Qfb, 0, QTFILE},	0,	0660},
	{"fbctl",	{Qfbctl, 0, QTFILE},	0,	0660},
	{"backlight",	{Qbacklight, 0, QTFILE}, 0,	0664},
};

static char Enobacklight[] = "no backlight";
static QLock fbl;		/* the mode, and who has the screen */
static int taken;		/* somebody has it */
static int attached;		/* by segattach */

static usize
fblen(void)
{
	return (usize)screen.fb.stride * screen.fb.height;
}

/* fbl is held */
static void
take(void)
{
	if(taken)
		error(Einuse);
	taken = 1;
	fbaway(1);
}

static void
give(void)
{
	qlock(&fbl);
	taken = 0;
	attached = 0;
	if(screen.blanked && screen.blank != nil){
		screen.blanked = 0;
		screen.blank(0);
	}
	fbaway(0);
	qunlock(&fbl);
}

static void
segfreed(Segment *s)
{
	USED(s);
	give();
}

usize
fbseglen(void)
{
	return screen.fb.va != nil ? PGROUND(fblen()) : 0;
}

/*
 * The screen at va, in a program's segments: len is what fbseglen said
 * when a place was found for it. The whole pages it's on: a framebuffer
 * that doesn't begin on one can't be attached.
 */
Segment*
fbsegattach(uintptr va, usize len)
{
	Segment *s;

	if(screen.fb.pa & (PGSIZE-1))
		error("the screen isn't on a page of its own");
	qlock(&fbl);
	if(waserror()){
		qunlock(&fbl);
		nexterror();
	}
	if(len != fbseglen())
		error("the screen's mode has changed");
	s = newphysseg(va, screen.fb.pa, len, screen.ram ? 0 : Mapcombine, nil);
	if(waserror()){
		putseg(s);
		nexterror();
	}
	take();
	poperror();
	attached = 1;
	s->freed = segfreed;
	poperror();
	qunlock(&fbl);
	return s;
}

/* a pixel's colours from its top bit down, and how wide: x8r8g8b8 */
static int
format(char *buf, int n, Fbinfo *fb)
{
	struct {
		char	c;
		int	shift, size;
	} f[3] = {{'r', fb->rshift, fb->rsize}, {'g', fb->gshift, fb->gsize}, {'b', fb->bshift, fb->bsize}}, t;
	int k, top;

	for(int i = 0; i < 3; i++)
		for(int j = i+1; j < 3; j++)
			if(f[j].shift > f[i].shift){
				t = f[i];
				f[i] = f[j];
				f[j] = t;
			}
	k = 0;
	buf[0] = 0;
	top = fb->bpp;
	for(int i = 0; i < 3; i++){
		if(top > f[i].shift + f[i].size)
			k += snprint(buf + k, n - k, "x%d", top - (f[i].shift + f[i].size));
		k += snprint(buf + k, n - k, "%c%d", f[i].c, f[i].size);
		top = f[i].shift;
	}
	if(top > 0)
		k += snprint(buf + k, n - k, "x%d", top);
	return k;
}

static void
ctlstate(char *buf, int n)
{
	char fmt[32];
	int k;

	if(screen.fb.va == nil){
		snprint(buf, n, "# no screen\n");
		return;
	}
	format(fmt, sizeof fmt, &screen.fb);
	k = snprint(buf, n, "mode %d %d %d %s\nstride %d\n", screen.fb.width, screen.fb.height, screen.fb.bpp, fmt, screen.fb.stride);
	if(screen.blank != nil)
		k += snprint(buf + k, n - k, "%s\n", screen.blanked ? "blank" : "unblank");
	snprint(buf + k, n - k, "# driver %s%s\n", screen.driver, screen.mode != nil ? ", which can change the mode" : "");
}

/* a decimal number up to max; -1 if it isn't one */
static int
num(char *s, int max)
{
	int v;

	if(*s == 0)
		return -1;
	for(v = 0; *s != 0; s++){
		if(*s < '0' || *s > '9')
			return -1;
		v = v*10 + (*s - '0');
		if(v > max)
			return -1;
	}
	return v;
}

/* mode W H D [format]: fbl is held */
static void
setmode(int nf, char **f)
{
	char fmt[32], *err;
	Fbroom *rm;
	Fbinfo fb;
	int w, h, d;

	w = num(f[1], Maxside);
	h = num(f[2], Maxside);
	d = num(f[3], 32);
	if(w <= 0 || h <= 0 || d <= 0)
		error(Ebadarg);
	if(nf == 5){
		format(fmt, sizeof fmt, &screen.fb);
		if(strcmp(f[4], fmt) != 0)
			errorf("the format is %s", fmt);
	}
	if(w == screen.fb.width && h == screen.fb.height && d == screen.fb.bpp)
		return;
	if(screen.mode == nil)
		error("the mode can't be changed");
	if(attached)
		error(Einuse);
	/* the console's memory first: once the hardware has changed there's no going back */
	if((rm = fbroom(w, h)) == nil)
		error(Enomem);
	fb = screen.fb;
	err = screen.mode(w, h, d, &fb);
	if(err != nil){
		fbroomfree(rm);
		fbredraw();		/* what was there may be gone */
		error(err);
	}
	fbnewmode(&fb, rm);
	if(screen.blanked){
		screen.blanked = 0;
		screen.blank(0);
	}
}

static void
fbctl(void *arg, int nf, char **f, char *line)
{
	int x, y, w, h;

	USED(arg);
	if(screen.fb.va == nil)
		error(Enoscreen);
	if((nf == 4 || nf == 5) && strcmp(f[0], "mode") == 0)
		setmode(nf, f);
	else if(nf == 2 && strcmp(f[0], "stride") == 0){
		if(num(f[1], Maxside*4) != screen.fb.stride)
			errorf("the stride is %d", screen.fb.stride);
	}else if(nf == 1 && (strcmp(f[0], "blank") == 0 || strcmp(f[0], "unblank") == 0)){
		if(screen.blank == nil)
			error("the screen can't be blanked");
		screen.blanked = f[0][0] == 'b';
		screen.blank(screen.blanked);
	}else if(nf == 5 && strcmp(f[0], "flush") == 0){
		x = num(f[1], Maxside);
		y = num(f[2], Maxside);
		w = num(f[3], Maxside);
		h = num(f[4], Maxside);
		if(x < 0 || y < 0 || w < 0 || h < 0)
			error(Ebadarg);
		if(screen.flush != nil)
			screen.flush(x, y, w, h, 0);
	}else
		errorf("unknown control message: %s", line);
}

/* fb's bytes, a piece at a time by way of the kernel's memory: the user's may be the screen itself, attached */
static long
fbrw(char *buf, long n, vlong off, int write)
{
	char *tmp;
	usize len;
	long k, done;
	int y, last;

	if(off < 0)
		error(Ebadarg);
	tmp = malloc(PGSIZE);
	if(tmp == nil)
		error(Enomem);
	if(waserror()){
		free(tmp);
		nexterror();
	}
	for(done = 0; done < n; done += k){
		k = n - done;
		if(k > (long)PGSIZE)
			k = PGSIZE;
		if(write)
			memmove(tmp, buf + done, k);
		qlock(&fbl);
		len = screen.fb.va != nil ? fblen() : 0;
		if((u64)off >= len)
			k = 0;
		else if((u64)k > len - off)
			k = len - off;
		if(k > 0 && write){
			memmove((char*)screen.fb.va + off, tmp, k);
			y = off / screen.fb.stride;
			last = (off + k - 1) / screen.fb.stride;
			if(screen.flush != nil)
				screen.flush(0, y, screen.fb.width, last - y + 1, 0);
		}else if(k > 0)
			memmove(tmp, (char*)screen.fb.va + off, k);
		qunlock(&fbl);
		if(k == 0)
			break;
		if(!write)
			memmove(buf + done, tmp, k);
		off += k;
		bigbreathe();
	}
	if(write && done == 0 && n > 0)
		error("write beyond the screen's end");
	poperror();
	free(tmp);
	return done;
}

static Chan*
fbattach(char *spec)
{
	return devattach('v', spec);
}

static Chan*
fbwalk(Chan *c, char *name)
{
	return devwalk(c, name, fbdir, nelem(fbdir), devgen);
}

static int
fbstat(Chan *c, uchar *db, int n)
{
	fbdir[Qfb].length = screen.fb.va != nil ? fblen() : 0;
	return devstat(c, db, n, fbdir, nelem(fbdir), devgen);
}

static Chan*
fbopen(Chan *c, int omode)
{
	c = devopen(c, omode, fbdir, nelem(fbdir), devgen);
	if(c->qid.path == Qfb && c->mode != OREAD){
		qlock(&fbl);
		if(waserror()){
			qunlock(&fbl);
			c->flag &= ~COPEN;
			nexterror();
		}
		if(screen.fb.va == nil)
			error(Enoscreen);
		take();
		poperror();
		qunlock(&fbl);
	}
	return c;
}

static void
fbclose(Chan *c)
{
	if(c->qid.path == Qfb && (c->flag & COPEN) && c->mode != OREAD)
		give();
}

static long
fbread(Chan *c, void *buf, long n, vlong off)
{
	char tmp[Ctlmax];
	int v;

	switch((int)c->qid.path){
	case Qdir:
		fbdir[Qfb].length = screen.fb.va != nil ? fblen() : 0;
		return devdirread(c, buf, n, fbdir, nelem(fbdir), devgen);
	case Qfb:
		return fbrw(buf, n, off, 0);
	case Qfbctl:
		ctlstate(tmp, sizeof tmp);
		return ctlread(c, buf, n, off, tmp, "mode w h d [format]\nblank\nunblank\nflush x y w h\n");
	case Qbacklight:
		v = archbacklight();
		if(v < 0)
			return readstr(off, buf, n, "none\n");
		snprint(tmp, sizeof tmp, "%d\n", v);
		return readstr(off, buf, n, tmp);
	}
	error(Egreg);
}

/* a number from 0 to 100 */
static long
setbacklight(char *buf, long n)
{
	int v, i;

	v = 0;
	for(i = 0; i < n && buf[i] >= '0' && buf[i] <= '9' && v <= 100; i++)
		v = v*10 + (buf[i] - '0');
	if(i == 0 || v > 100 || (i < n && buf[i] != '\n'))
		error("bad brightness: 0 to 100");
	if(archsetbacklight(v) < 0)
		error(Enobacklight);
	return n;
}

static long
fbwrite(Chan *c, void *buf, long n, vlong off)
{
	switch((int)c->qid.path){
	case Qfb:
		return fbrw(buf, n, off, 1);
	case Qfbctl:
		qlock(&fbl);
		if(waserror()){
			qunlock(&fbl);
			nexterror();
		}
		ctlwrite(c, buf, n, fbctl, nil);
		poperror();
		qunlock(&fbl);
		return n;
	case Qbacklight:
		return setbacklight(buf, n);
	}
	error(Eperm);
}

Dev fbdevtab = {
	.dc = 'v',
	.name = "screen",
	.attach = fbattach,
	.walk = fbwalk,
	.stat = fbstat,
	.open = fbopen,
	.create = devcreate,
	.close = fbclose,
	.read = fbread,
	.write = fbwrite,
	.remove = devremove,
	.wstat = devwstat,
};
