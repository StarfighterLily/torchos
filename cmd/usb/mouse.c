#include <u.h>
#include <libc.h>
#include <usb.h>

/*
 * usb/mouse: the driver of a USB mouse, or tablet (usb(4)), run by usb/start.
 * Its report descriptor says where in a report the movement, the buttons
 * and the wheel are, and whether it says how far it has moved or where it
 * is; what they come to is written to /dev/mousein.
 *
 *	usb/mouse device interface
 */

enum {
	Setidle	= 10,
	Setproto = 11,
	Reportproto = 1,
	Absmax	= 32767,
	Wheelmax = 8,
	Movemax	= 10000,
};

static Hid hid;

static int
clip(int v, int max)
{
	return v > max ? max : v < -max ? -max : v;
}

static int
scale(Hidfield *f, int v)
{
	if(f->max <= f->min || v <= f->min)
		return 0;
	if(v >= f->max)
		return Absmax;
	return ((vlong)v - f->min) * Absmax / ((vlong)f->max - f->min);
}

static void
report(int out, Hidfield *x, Hidfield *y, uchar *r, int n)
{
	/* HID's first three buttons: left, right, middle */
	static int bits[] = {1, 4, 2};
	static int buttons;
	Hidfield *w;
	int vx, vy, vw, b, i, v;
	char buf[64];

	if(!hidvalue(&hid, x, r, n, &vx) || !hidvalue(&hid, y, r, n, &vy))
		return;
	b = buttons;
	for(i = 0; i < hid.n; i++)
		if(hid.f[i].page == Pgbutton && hid.f[i].usage >= 1 && hid.f[i].usage <= 3 && hid.f[i].app == x->app &&
		   hidvalue(&hid, &hid.f[i], r, n, &v))
			b = v ? b | bits[hid.f[i].usage - 1] : b & ~bits[hid.f[i].usage - 1];
	buttons = b;
	vw = 0;
	if((w = hidfind(&hid, x->app, Pgdesktop, Uwheel)) != nil)
		hidvalue(&hid, w, r, n, &vw);
	vw = clip(vw, Wheelmax);
	if(x->flags & Hrelative)
		n = snprint(buf, sizeof buf, "m %d %d %d %d\n", clip(vx, Movemax), clip(vy, Movemax), b, vw);
	else
		n = snprint(buf, sizeof buf, "a %d %d %d %d %d\n", scale(x, vx), scale(y, vy), Absmax, b, vw);
	write(out, buf, n);
}

void
main(int argc, char *argv[])
{
	static uchar buf[Usbmaxctl];
	Hidfield *x, *y;
	Uifdesc f;
	Uepdesc e;
	Usb *d;
	int in, out, n, no;

	ARGBEGIN{
	default:
		argc = 0;
	}ARGEND
	if(argc != 2){
		fprint(2, "usage: usb/mouse device interface\n");
		exits("usage");
	}
	no = atoi(argv[1]);
	if((d = usbopen(argv[0])) == nil)
		usbdied();
	if(usbif(d, no, 0, &f) < 0 || usbfindep(&f, Epintr, 1, &e) < 0)
		sysfatal("not a mouse");
	if((n = hidreportdesc(d, &f, buf, sizeof buf)) < 0)
		usbdied();
	if(hidparse(buf, n, &hid) < 0)
		sysfatal("bad report descriptor");
	if((x = hidfind(&hid, Umouse, Pgdesktop, Ux)) == nil)
		x = hidfind(&hid, Upointer, Pgdesktop, Ux);
	if(x == nil || (y = hidfind(&hid, x->app, Pgdesktop, Uy)) == nil)
		exits(nil);		/* some other device for people */
	if((out = open("/dev/mousein", OWRITE)) < 0)
		sysfatal("/dev/mousein: %r");
	if(f.sub == 1)
		usbput(d, Rclass|Riface, Setproto, Reportproto, no, nil, 0);
	usbput(d, Rclass|Riface, Setidle, 0, no, nil, 0);
	if((in = usbepopen(d, &e)) < 0)
		usbdied();
	while((n = read(in, buf, 1024)) >= 0)
		report(out, x, y, buf, n);
	usbdied();
}
