#include <u.h>
#include <libc.h>
#include <usb.h>

/*
 * usb/hub: a USB 2.0 hub's driver (usb(4)), run by usb/start (Universal
 * Serial Bus Specification 2.0, 11). Its ports are powered and watched;
 * the kernel is told, by the hub's ctl, what's plugged into one, once it
 * has been reset, and what's unplugged.
 *
 *	usb/hub device interface
 *
 * A USB 3 hub is two, a SuperSpeed one beside a 2.0 one. The 2.0 one is
 * driven, and what's plugged in falls back to it, the other's ports having
 * no power.
 */

enum {
	/* features of ports (11.24.2, table 11-17), and the bits of a port's status and change (table 11-21) */
	Freset	= 4,
	Fpower	= 8,
	Fcconnect = 16,
	Fcreset	= 20,
	Sconnect = 1<<0,
	Senable	= 1<<1,
	Sreset	= 1<<4,
	Slow	= 1<<9,
	Shigh	= 1<<10,
	Cconnect = 1<<16,
	Cenable	= 1<<17,
	Creset	= 1<<20,

	Settle	= 100,		/* ms something's plugged in before it's reset */
	Pause	= 20,
	Resetms	= 500,
	Recover	= 20,
	Tries	= 3,
	Maxport	= 255,
};

static Usb *hub;
static int nport;
static uchar there[Maxport+1];	/* the kernel knows of something on the port */

static u32
status(int p)
{
	uchar b[4];

	if(usbget(hub, Rclass|Rother, Rgetstatus, 0, p, b, 4) != 4)
		usbdied();
	return b[0] | b[1]<<8 | b[2]<<16 | (u32)b[3]<<24;
}

static int
feature(int p, int f, int on)
{
	return usbput(hub, Rclass|Rother, on ? Rsetfeature : Rclearfeature, f, p, nil, 0);
}

/* every change there has been, seen */
static u32
ack(int p)
{
	u32 s;

	s = status(p);
	for(int i = 0; i < 5; i++)
		if(s & Cconnect<<i)
			feature(p, Fcconnect + i, 0);
	return s;
}

static void
gone(int p)
{
	if(there[p])
		usbctl(hub, "detach %d", p);
	there[p] = 0;
}

static void
plugged(int p)
{
	int i, ms;
	u32 s;

	for(ms = 0; ms < Settle; ms += Pause){
		sleep(Pause);
		s = ack(p);
		if(!(s & Sconnect))
			return;
		if(s & Cconnect)
			ms = 0;
	}
	for(i = 0; i < Tries; i++){
		if(feature(p, Freset, 1) < 0)
			return;
		for(ms = 0; ; ms += Pause){
			sleep(Pause);
			s = status(p);
			if((s & Creset) || !(s & Sconnect) || ms >= Resetms)
				break;
		}
		ack(p);
		if(!(s & Sconnect))
			return;
		if(!(s & Senable))
			continue;
		sleep(Recover);
		if(usbctl(hub, "attach %d %s", p, s & Slow ? "low" : s & Shigh ? "high" : "full") == 0){
			there[p] = 1;
			return;
		}
	}
	fprint(2, "usb/hub %s: port %d: %r\n", hub->no, p);
}

static void
port(int p)
{
	u32 s;

	s = ack(p);
	if((s & Cconnect) || !(s & Sconnect))
		gone(p);
	if((s & Sconnect) && there[p] && (s & Cenable) && !(s & Senable))
		gone(p);		/* the hub has turned it off: begin again */
	if((s & Sconnect) && !there[p])
		plugged(p);
}

void
main(int argc, char *argv[])
{
	uchar desc[256], buf[1024];
	Uifdesc f;
	Uepdesc e;
	int fd, n, p, mtt;

	ARGBEGIN{
	default:
		argc = 0;
	}ARGEND
	if(argc != 2){
		fprint(2, "usage: usb/hub device interface\n");
		exits("usage");
	}
	if((hub = usbopen(argv[0])) == nil)
		usbdied();
	/* of a high speed hub's settings, the one with a transaction translator a port if it has it (11.23.1) */
	mtt = 0;
	if(hub->proto == 2 && usbif(hub, atoi(argv[1]), 1, &f) == 0 && usbctl(hub, "alt %s 1", argv[1]) == 0)
		mtt = 1;
	if((!mtt && usbif(hub, atoi(argv[1]), 0, &f) < 0) || usbfindep(&f, Epintr, 1, &e) < 0)
		sysfatal("not a hub");
	/* 11.23.2.1 */
	if((n = usbget(hub, Rclass|Rdev, Rgetdesc, Dhub<<8, 0, desc, sizeof desc - 1)) < 7 || desc[1] != Dhub)
		sysfatal("not a hub of USB 2.0's");
	nport = desc[2];
	if(usbctl(hub, "hub %d %d %d", nport, desc[3]>>5 & 3, mtt) < 0)
		usbdied();
	if((fd = usbepopen(hub, &e)) < 0)
		usbdied();
	for(p = 1; p <= nport; p++)
		feature(p, Fpower, 1);
	sleep(2*desc[5] + Settle);
	for(p = 1; p <= nport; p++)
		port(p);
	/* each report is a bit for each port that has changed */
	while((n = read(fd, buf, sizeof buf)) >= 0)
		for(p = 1; p <= nport && p/8 < n; p++)
			if(buf[p/8] & 1<<p%8)
				port(p);
	usbdied();
}
