/*
 * usb.h: USB devices for their drivers (docs/userland.md, "Libraries";
 * usb(2)): a device's files in /dev/usb (usb(3)), its descriptors taken
 * apart (desc.h, the kernel's), control transfers, and HID's report
 * descriptors. Needs <u.h> and <libc.h> first.
 */
#include <desc.h>

typedef struct Usb Usb;
typedef struct Hid Hid;
typedef struct Hidfield Hidfield;

enum {
	/* a setup's first byte */
	Rh2d	= 0<<7,
	Rd2h	= 1<<7,
	Rstd	= 0<<5,
	Rclass	= 1<<5,
	Rvendor	= 2<<5,
	Rdev	= 0,
	Riface	= 1,
	Rep	= 2,
	Rother	= 3,

	/* and its second, of those that are the standard's */
	Rgetstatus = 0,
	Rclearfeature = 1,
	Rsetfeature = 3,
	Rgetdesc = 6,

	/* classes */
	Cdevice	= 0,
	Caudio	= 1,
	Ccomm	= 2,
	Chid	= 3,
	Cstorage = 8,
	Chub	= 9,
	Cdata	= 10,
	Cvendor	= 0xff,

	Usbmaxctl = 4096,	/* a control transfer's data */
};

struct Usb {
	char	no[12];
	char	dir[32];	/* /dev/usb/N */
	int	ep0;		/* its file descriptor */
	int	vid, did;
	int	class, sub, proto;
	int	mfr, product, serial;	/* strings */
	uchar	*confs;		/* the configurations' descriptors */
	int	nconfs;
	const uchar *conf;	/* the one it's in, or usbpick's */
	int	nconf;
	int	value;		/* its number; 0: none yet */
};

Usb*	usbopen(char *no);	/* device no, or its directory's name; nil */
void	usbclose(Usb*);
int	usbpick(Usb*, int value);	/* conf is that one; -1, if there's none. The device isn't told */
int	usbctl(Usb*, char *fmt, ...);	/* a command to its ctl */
int	usbif(Usb*, int no, int alt, Uifdesc*);	/* the interface in conf, in that setting (-1: the first): or -1 */
int	usbfindep(Uifdesc*, int type, int in, Uepdesc*);	/* its first endpoint of that type and direction, or -1 */
int	usbepopen(Usb*, Uepdesc*);	/* a file descriptor for it, or -1 */
long	usbget(Usb*, int type, int req, int value, int index, void *buf, int n);	/* a control transfer in: bytes */
int	usbput(Usb*, int type, int req, int value, int index, void *buf, int n);	/* and out: 0 */
int	usbunhalt(Usb*, Uepdesc*);	/* CLEAR_FEATURE(ENDPOINT_HALT) */
char*	usbstring(Usb*, int i, char *buf, int n);	/* string i as UTF-8, in buf; "" if it has none */
noreturn void	usbdied(void);	/* a driver's end, when a read or write of its device fails: said so, unless the device has gone */
int	usbwait(char *no);	/* a file descriptor whose read ends when it's unplugged */

/*
 * A HID report descriptor (Device Class Definition for Human Interface
 * Devices 1.11, 6.2.2): what its input reports have in them, a field for
 * each value.
 */
enum {
	Maxhidfield = 256,

	/* usage pages, and some usages (HID Usage Tables 1.12) */
	Pgdesktop = 1,
	Pgkeys	= 7,
	Pgbutton = 9,
	Upointer = 1,
	Umouse	= 2,
	Ukeyboard = 6,
	Ux	= 0x30,
	Uy	= 0x31,
	Uwheel	= 0x38,

	/* Hidfield.flags: the bits of an Input item */
	Hconst	= 1<<0,
	Hvariable = 1<<1,	/* else an array: the value says which usage it is */
	Hrelative = 1<<2,
};

struct Hidfield {
	u8	id;		/* its report's */
	u8	flags;
	u8	size;		/* bits: at most 32 */
	u16	bit;		/* where in the report, after the id if there are any */
	u16	page;
	u16	usage;
	u16	app;		/* what it's part of: the top collection's usage, if its page is the desktop's */
	s32	min, max;
};

struct Hid {
	Hidfield f[Maxhidfield];
	int	n;
	int	ids;		/* reports begin with an id */
};

int	hidreportdesc(Usb*, Uifdesc*, uchar*, int max);	/* a HID interface's report descriptor: how long, or -1 */
int	hidparse(const uchar*, int n, Hid*);	/* -1 if it makes no sense */
int	hidvalue(Hid*, Hidfield*, const uchar *report, int n, int *v);	/* 0 if it isn't in this report */
Hidfield* hidfind(Hid*, int app, int page, int usage);	/* the first of them (app -1: of any), or nil */

/* NCM's blocks of frames (ncm.c) */
enum {
	Ncmalign = 256,		/* what a device may ask of where a frame is in one */
	Ncmhdr	= 28 + Ncmalign,
};
int	ncmunpack(const uchar*, int n, void (*fn)(void*, const uchar*, int), void *arg);	/* each frame in it: how many, or -1 */
int	ncmpack(uchar *to, int seq, const uchar *frame, int n, int divisor, int rem);	/* a block of one, Ncmhdr longer at most: how long */
