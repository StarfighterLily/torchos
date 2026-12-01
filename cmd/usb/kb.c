#include <u.h>
#include <libc.h>
#include <usb.h>

/*
 * usb/kb: a USB keyboard's driver (usb(4)), run by usb/start. The keyboard
 * is put in its boot protocol (Device Class Definition for Human Interface
 * Devices 1.11, appendix B.1), whose reports all have one form: the
 * modifiers, then up to six keys that are down, by their numbers in the
 * HID Usage Tables (1.12, section 10). What has changed since the report
 * before is written to /dev/kbdin, as lines like /dev/kbd's.
 *
 *	usb/kb device interface
 *
 * The keyboard doesn't repeat a key that's held: a second process does,
 * woken by the first whenever the last key pressed changes.
 */

enum {
	Setidle	= 10,
	Setproto = 11,
	Nkey	= 6,
	Report	= 8,
	First	= 400,		/* ms a key's held before it repeats */
	Again	= 33,
};

static char *keys[256] = {
	[4] = "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m",
	"n", "o", "p", "q", "r", "s", "t", "u", "v", "w", "x", "y", "z",
	[30] = "1", "2", "3", "4", "5", "6", "7", "8", "9", "0",
	[40] = "enter", "esc", "backspace", "tab", "space", "-", "=", "[", "]", "\\", "\\", ";", "'", "`", ",", ".", "/", "caps",
	[58] = "f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "f10", "f11", "f12",
	[71] = "scroll", [73] = "ins", "home", "pgup", "del", "end", "pgdown", "right", "left", "down", "up", "num",
	[84] = "kp/", "kp*", "kp-", "kp+", "kpenter", "kp1", "kp2", "kp3", "kp4", "kp5", "kp6", "kp7", "kp8", "kp9", "kp0", "kp.",
	[100] = "102", "menu",
	[224] = "lctl", "lshift", "lalt", "lsuper", "rctl", "rshift", "ralt", "rsuper",
};

static int kbdin;
static char *volatile held;	/* the key that's repeating, or nil */
static long sem;		/* it has changed */

static void
key(char *name, int down)
{
	char buf[32];
	int n;

	n = snprint(buf, sizeof buf, "%c %s\n", down ? 'd' : 'u', name);
	write(kbdin, buf, n);
}

static void
repeat(void)
{
	long ms;
	char *k;

	ms = 0;
	for(;;){
		if(held == nil){
			if(semacquire(&sem, 1) > 0)
				ms = First;
		}else if(tsemacquire(&sem, ms) > 0)
			ms = First;
		else if((k = held) != nil){
			key(k, 1);
			ms = Again;
		}
	}
}

/* a modifier or a lock isn't worth repeating */
static int
repeats(int k)
{
	return k < 224 && k != 57 && k != 71 && k != 83;
}

static int
has(uchar *r, int k)
{
	if(k >= 224)
		return r[0]>>(k - 224) & 1;
	for(int i = 0; i < Nkey; i++)
		if(r[2+i] == k)
			return 1;
	return 0;
}

/* what was down and isn't, then what is and wasn't */
static void
report(uchar *old, uchar *new)
{
	int k;

	for(k = 4; k < 232; k++)
		if(keys[k] != nil && has(old, k) && !has(new, k)){
			if(held == keys[k]){
				held = nil;
				semrelease(&sem, 1);
			}
			key(keys[k], 0);
		}
	/* the modifiers first */
	for(k = 231; k >= 4; k--)
		if(keys[k] != nil && !has(old, k) && has(new, k)){
			key(keys[k], 1);
			if(repeats(k)){
				held = keys[k];
				semrelease(&sem, 1);
			}
		}
}

/* it won't be told which protocol (VirtualBox's), but its reports are the boot protocol's, as its report descriptor has them */
static int
bootform(Usb *d, Uifdesc *f)
{
	static uchar buf[Usbmaxctl];
	static Hid hid;
	Hidfield *shift, *key;
	int n;

	if((n = hidreportdesc(d, f, buf, sizeof buf)) < 0 || hidparse(buf, n, &hid) < 0 || hid.ids)
		return 0;
	if((shift = hidfind(&hid, Ukeyboard, Pgkeys, 224)) == nil || shift->bit != 0 || shift->size != 1)
		return 0;
	for(key = hid.f; key < hid.f + hid.n; key++)
		if(key->page == Pgkeys && !(key->flags & Hvariable))
			return key->bit == 16 && key->size == 8;
	return 0;
}

void
main(int argc, char *argv[])
{
	uchar buf[1024], old[Report], new[Report];
	Uifdesc f;
	Uepdesc e;
	Usb *d;
	int fd, n, no, pid;

	ARGBEGIN{
	default:
		argc = 0;
	}ARGEND
	if(argc != 2){
		fprint(2, "usage: usb/kb device interface\n");
		exits("usage");
	}
	no = atoi(argv[1]);
	if((d = usbopen(argv[0])) == nil)
		usbdied();
	if(usbif(d, no, 0, &f) < 0 || usbfindep(&f, Epintr, 1, &e) < 0)
		sysfatal("not a keyboard");
	if((kbdin = open("/dev/kbdin", OWRITE)) < 0)
		sysfatal("/dev/kbdin: %r");
	if(usbput(d, Rclass|Riface, Setproto, 0, no, nil, 0) < 0 && !bootform(d, &f))
		sysfatal("no boot protocol: %r");
	usbput(d, Rclass|Riface, Setidle, 0, no, nil, 0);	/* a report when something changes; some refuse, and do it anyway */
	if((fd = usbepopen(d, &e)) < 0)
		usbdied();
	rfork(RFNOTEG);
	if((pid = rfork(RFPROC|RFMEM|RFNOWAIT)) == 0)
		repeat();
	memset(old, 0, sizeof old);
	while((n = read(fd, buf, sizeof buf)) >= 0){
		if(n < Report)
			continue;
		memmove(new, buf, Report);
		if(new[2] == 1)
			continue;		/* too many keys at once to tell which */
		report(old, new);
		memmove(old, new, Report);
	}
	if(pid > 0)
		postnote(PNPROC, pid, "kill");
	usbdied();
}
