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
 * killed.
 *
 * Owed: touch, cursor and pointerctl (N8, with Lantern). Until bind
 * (N4) puts it in /dev, a program opens it as #m/mouse.
 */

enum {
	Qdir,
	Qmouse,
};

static Dirtab mousedir[] = {
	{".",		{Qdir, 0, QTDIR},	0,	DMDIR|0555},
	{"mouse",	{Qmouse, 0, QTFILE},	0,	0444},
};

static QLock mouserl;		/* one reader at a time: mouse.c has one Rendez, and a fork shares the open file */
static Lock mouselock;
static int mouseopened;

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
	if(c->qid.path == Qmouse){
		ilock(&mouselock);
		if(mouseopened){
			iunlock(&mouselock);
			c->flag &= ~COPEN;
			error(Einuse);
		}
		mouseopened = 1;
		iunlock(&mouselock);
	}
	return c;
}

static void
mouseclose(Chan *c)
{
	if(c->qid.path == Qmouse && (c->flag & COPEN)){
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

	USED(off);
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
	}
	error(Egreg);
}

static long
mousewrite(Chan *c, void *buf, long n, vlong off)
{
	USED(c);
	USED(buf);
	USED(n);
	USED(off);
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
