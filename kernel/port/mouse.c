#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * The pointer (docs/graphics.md, "Pointer"): where it is and which buttons
 * are down. Drivers of relative devices (a PS/2 mouse) report movement,
 * which is added up into a position kept on the screen; those of absolute
 * ones (a tablet) say where it is. #m/mouse serves the changes (devmouse.c).
 *
 * Changes not yet read queue, so that a click between two reads isn't
 * lost. One that only moves the pointer takes the place of another such
 * at the queue's end, and when the queue is full the last is replaced.
 */

enum {
	Nev	= 64,
	Slow	= 4,		/* a report of no more than this isn't accelerated */
	Maxaccel = 8,
};

typedef struct Mev Mev;
struct Mev {
	int	x, y;
	int	buttons;
	int	moved;		/* it only moved */
	u64	msec;
};

static struct {
	Lock	l;
	int	x, y;
	int	buttons;
	int	accel;
	int	swap;
	Mev	ev[Nev];
	uint	er, ew;
	Rendez	r;		/* mouseread, waiting for a change */
} mouse = {
	.accel = 1,
};

static int
clip(int v, int max)
{
	if(v >= max)
		v = max - 1;
	return v < 0 ? 0 : v;
}

/* the change there has been, queued; mouse.l is held */
static void
queue(int x, int y, int buttons)
{
	Mev *e;
	int w, h, b, moved;

	fbsize(&w, &h);
	moved = buttons == mouse.buttons;
	mouse.x = clip(x, w);
	mouse.y = clip(y, h);
	mouse.buttons = buttons;
	b = buttons;
	if(mouse.swap)
		b = (b & ~(Bleft|Bright)) | (b & Bleft ? Bright : 0) | (b & Bright ? Bleft : 0);
	e = &mouse.ev[(mouse.ew - 1) % Nev];
	if(mouse.ew == mouse.er || (mouse.ew - mouse.er < Nev && !(moved && e->moved)))
		e = &mouse.ev[mouse.ew++ % Nev];
	e->x = mouse.x;
	e->y = mouse.y;
	e->buttons = b;
	e->moved = moved;
	e->msec = ticks * (1000/HZ);
}

static void
changed(void)
{
	wakeup(&mouse.r);
	fbcursormoved();
}

static int
quicken(int d)
{
	return d > Slow || d < -Slow ? d * mouse.accel : d;
}

/* called by drivers at interrupt level, or by their processes */
void
mousetrack(int dx, int dy, int buttons)
{
	ilock(&mouse.l);
	queue(mouse.x + quicken(dx), mouse.y + quicken(dy), buttons);
	iunlock(&mouse.l);
	changed();
}

void
mouseabs(int x, int y, int max, int buttons)
{
	int w, h;

	if(max <= 0)
		return;
	fbsize(&w, &h);
	ilock(&mouse.l);
	queue((vlong)x * w / (max + 1), (vlong)y * h / (max + 1), buttons);
	iunlock(&mouse.l);
	changed();
}

void
mousewheel(int notches)
{
	int b;

	b = notches > 0 ? Bup : Bdown;
	if(notches < 0)
		notches = -notches;
	ilock(&mouse.l);
	for(; notches > 0; notches--){
		queue(mouse.x, mouse.y, mouse.buttons | b);
		queue(mouse.x, mouse.y, mouse.buttons & ~b);
	}
	iunlock(&mouse.l);
	changed();
}

void
mouseto(int x, int y)
{
	ilock(&mouse.l);
	queue(x, y, mouse.buttons);
	iunlock(&mouse.l);
	changed();
}

void
mouseflush(void)
{
	ilock(&mouse.l);
	mouse.er = mouse.ew;
	iunlock(&mouse.l);
}

void
mousewhere(int *x, int *y)
{
	*x = mouse.x;
	*y = mouse.y;
}

static int
haveevent(void *v)
{
	USED(v);
	return mouse.er != mouse.ew;
}

/* Plan 9's mouse file: m, then x, y, buttons and milliseconds, each 11 wide and a blank */
int
mouseread(char *buf, int n)
{
	Mev e;

	sleep(&mouse.r, haveevent, nil);
	ilock(&mouse.l);
	e = mouse.ev[mouse.er % Nev];
	if(mouse.er != mouse.ew)
		mouse.er++;		/* unless mouseflush came in between: then it's one read again */
	iunlock(&mouse.l);
	return snprint(buf, n, "m%11d %11d %11d %11llu ", e.x, e.y, e.buttons, e.msec);
}

/* a command written to pointerctl: accel 1-8, swap on|off */
int
mousectl(int nf, char **f)
{
	int on;

	if(nf != 2)
		return -1;
	if(strcmp(f[0], "accel") == 0 && f[1][0] >= '1' && f[1][0] <= '0' + Maxaccel && f[1][1] == 0){
		mouse.accel = f[1][0] - '0';
		return 0;
	}
	if(strcmp(f[0], "swap") == 0 && ((on = strcmp(f[1], "on") == 0) || strcmp(f[1], "off") == 0)){
		mouse.swap = on;
		return 0;
	}
	return -1;
}

int
mousectlread(char *buf, int n)
{
	return snprint(buf, n, "accel %d\nswap %s\n", mouse.accel, mouse.swap ? "on" : "off");
}
