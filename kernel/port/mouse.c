#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * The pointer (docs/graphics.md, "Pointer"): where it is and which buttons
 * are down. Drivers of relative devices (a PS/2 mouse) report movement,
 * which is added up into a position kept on the screen. #m serves this as
 * a file at N8; until then the monitor's `mouse` reads it.
 */

static struct {
	Lock	l;
	int	x, y;
	int	buttons;	/* 1 left, 2 middle, 4 right, as Plan 9 counts them */
	int	changed;
	Rendez	r;		/* mouseread, waiting for a change */
} mouse;

static int
clip(int v, int max)
{
	if(v >= max)
		v = max - 1;
	return v < 0 ? 0 : v;
}

/* called by drivers at interrupt level; dy grows down the screen */
void
mousetrack(int dx, int dy, int buttons)
{
	int w, h;

	fbsize(&w, &h);
	ilock(&mouse.l);
	mouse.x = clip(mouse.x + dx, w);
	mouse.y = clip(mouse.y + dy, h);
	mouse.buttons = buttons;
	mouse.changed = 1;
	iunlock(&mouse.l);
	wakeup(&mouse.r);
}

static int
changed(void *v)
{
	USED(v);
	return mouse.changed;
}

/* Plan 9's mouse file: m, then x, y, buttons and milliseconds, each 11 wide and a blank */
int
mouseread(char *buf, int n)
{
	int x, y, b;

	sleep(&mouse.r, changed, nil);
	ilock(&mouse.l);
	x = mouse.x;
	y = mouse.y;
	b = mouse.buttons;
	mouse.changed = 0;
	iunlock(&mouse.l);
	return snprint(buf, n, "m%11d %11d %11d %11llu ", x, y, b, ticks * (1000/HZ));
}
