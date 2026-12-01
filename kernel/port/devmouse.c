#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #m, the pointer (docs/graphics.md, "Pointer"): mouse, whose each read
 * waits for the pointer to change and gives where it is, in Plan 9's
 * format (mouse.c keeps it). A read gives one whole message, cut to what
 * was asked. It is open once at a time, as Plan 9's is: a second reader
 * queued behind one that waits for a mouse that never moves could not be
 * killed. What happened before it was opened isn't seen. Writing "m x y"
 * puts the pointer there.
 *
 * cursor is the console's cursor (drivers/fb.c draws it), Plan 9's: where
 * the image's corner is from the pointer, x and y (4 bytes each, little-
 * endian), then the bits to be light and those to be dark, 16 by 16; or 32
 * by 32. A shorter write takes it away. Lantern draws a cursor of its own.
 * pointerctl is how the pointer moves.
 *
 * Owed: touch, with the hardware for it.
 */

enum {
	Qdir,
	Qmouse,
	Qcursor,
	Qpointerctl,

	Cursor16 = 8 + 2*16*16/8,
	Cursor32 = 8 + 2*32*32/8,
	Curoff	= 64,		/* a cursor's corner is no further from the pointer */
};

static Dirtab mousedir[] = {
	{".",		{Qdir, 0, QTDIR},	0,	DMDIR|0555},
	{"mouse",	{Qmouse, 0, QTFILE},	0,	0664},
	{"cursor",	{Qcursor, 0, QTFILE},	0,	0664},
	{"pointerctl",	{Qpointerctl, 0, QTFILE}, 0,	0664},
};

static QLock mouserl;		/* one reader at a time: mouse.c has one Rendez, and a fork shares the open file */
static Lock mouselock;
static int mouseopened;
static uchar curimage[Cursor32];
static int ncurimage;

static Chan*
mouseattach(char *spec)
{
	return devattach('m', spec);
}

static Chan*
mousewalk(Chan *c, char *name)
{
	return devwalk(c, name, mousedir, nelem(mousedir), devgen);
}

static int
mousestat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, mousedir, nelem(mousedir), devgen);
}

static Chan*
mouseopen(Chan *c, int omode)
{
	c = devopen(c, omode, mousedir, nelem(mousedir), devgen);
	if(c->qid.path == Qmouse && c->mode != OWRITE){
		ilock(&mouselock);
		if(mouseopened){
			iunlock(&mouselock);
			c->flag &= ~COPEN;
			error(Einuse);
		}
		mouseopened = 1;
		iunlock(&mouselock);
		mouseflush();
	}
	return c;
}

static void
mouseclose(Chan *c)
{
	if(c->qid.path == Qmouse && (c->flag & COPEN) && c->mode != OWRITE){
		ilock(&mouselock);
		mouseopened = 0;
		iunlock(&mouselock);
	}
}

static long
mouseread1(Chan *c, void *buf, long n, vlong off)
{
	char msg[64];
	int k;

	switch((int)c->qid.path){
	case Qdir:
		return devdirread(c, buf, n, mousedir, nelem(mousedir), devgen);
	case Qmouse:
		qlock(&mouserl);
		up->psstate = "Mouse";
		if(waserror()){
			up->psstate = nil;
			qunlock(&mouserl);
			nexterror();
		}
		k = mouseread(msg, sizeof msg);
		poperror();
		up->psstate = nil;
		qunlock(&mouserl);
		if(k > n)
			k = n;
		memmove(buf, msg, k);
		return k;
	case Qcursor:
		k = ncurimage;
		if(off < 0 || off >= k)
			return 0;
		if(n > k - off)
			n = k - off;
		memmove(buf, curimage + off, n);
		return n;
	case Qpointerctl:
		mousectlread(msg, sizeof msg);
		return ctlread(c, buf, n, off, msg, "accel 1-8\nswap on|off\n");
	}
	error(Egreg);
}

static void
pointerctl(void *arg, int nf, char **f, char *line)
{
	USED(arg);
	if(mousectl(nf, f) < 0)
		errorf("unknown control message: %s", line);
}

/* a decimal number at *p, moved past it; -1 if there isn't one, or it's past any screen */
static int
number(char **p)
{
	int v;

	while(**p == ' ')
		++*p;
	if(**p < '0' || **p > '9')
		return -1;
	for(v = 0; **p >= '0' && **p <= '9'; ++*p){
		v = v*10 + (**p - '0');
		if(v > 100000)
			return -1;
	}
	return v;
}

static long
mousewrite(Chan *c, void *buf, long n, vlong off)
{
	uchar img[Cursor32];
	char msg[64], *p;
	int x, y;

	USED(off);
	switch((int)c->qid.path){
	case Qmouse:
		if(n >= (long)sizeof msg)
			error(Etoobig);
		memmove(msg, buf, n);
		msg[n] = 0;
		p = msg;
		if(*p++ != 'm' || (x = number(&p)) < 0 || (y = number(&p)) < 0)
			error(Ebadarg);
		mouseto(x, y);
		return n;
	case Qcursor:
		if(n > Cursor16 && n != Cursor32)
			error(Ebadarg);
		memmove(img, buf, n);
		for(int i = 0; n >= Cursor16 && i < 8; i += 4){
			x = (int)(img[i] | img[i+1]<<8 | img[i+2]<<16 | (u32)img[i+3]<<24);
			if(x < -Curoff || x > Curoff)
				error(Ebadarg);
		}
		ncurimage = n < Cursor16 ? 0 : n;
		memmove(curimage, img, ncurimage);
		fbcursor(curimage, ncurimage == 0 ? 0 : ncurimage == Cursor32 ? 32 : 16);
		return n;
	case Qpointerctl:
		ctlwrite(c, buf, n, pointerctl, nil);
		return n;
	}
	error(Eperm);
}

Dev mousedevtab = {
	.dc = 'm',
	.name = "mouse",
	.attach = mouseattach,
	.walk = mousewalk,
	.stat = mousestat,
	.open = mouseopen,
	.create = devcreate,
	.close = mouseclose,
	.read = mouseread1,
	.write = mousewrite,
	.remove = devremove,
	.wstat = devwstat,
};
