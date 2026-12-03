/*
 * usb.h: USB, between the host controllers' drivers (drivers/xhci.c), the
 * kernel's part (port/usb/usb.c: devices found and described) and #u
 * (port/usb/devusb.c). docs/platforms.md, "USB".
 */
#include "../port/usb/desc.h"

typedef struct Hci Hci;
typedef struct Udev Udev;
typedef struct Uep Uep;

enum {
	/* speeds, as xHCI numbers them */
	Ufull	= 1,
	Ulow	= 2,
	Uhigh	= 3,
	Usuper	= 4,
	Umaxspeed = 7,		/* 5 to 7 are SuperSpeedPlus's */

	Nuep	= 32,		/* a device's endpoints: number*2, and 1 more if in; 1 is endpoint 0 */
	Nualt	= 32,		/* interfaces whose setting is kept */
	Altunknown = 0xff,	/* a setting, when a change failed and so did going back */
	Usbmaxio = 64*KB,	/* bytes in one transfer */
	Usbmaxconf = 4*KB,	/* in one configuration's descriptors */
	Usbmaxctl = 4*KB,	/* in a control transfer's data */
	Usbmaxdepth = 5,	/* hubs in a row (USB 2.0, 4.1.1) */
	Usbmaxdev = 127,	/* devices at once */
	Usbmaxport = 255,	/* a hub's */
	Ctlms	= 5000,		/* what a control transfer is given (USB 2.0, 9.2.6.1) */

	/* bmRequestType (USB 2.0, 9.3) */
	Rh2d	= 0<<7,
	Rd2h	= 1<<7,
	Rstd	= 0<<5,
	Rclass	= 1<<5,
	Rdev	= 0,
	Riface	= 1,
	Rep	= 2,

	/* bRequest (9.4) */
	Rclearfeature = 1,
	Rsetaddr = 5,
	Rgetdesc = 6,
	Rsetconf = 9,
	Rsetiface = 11,
};

#define Estalled	"endpoint stalled"
#define Etimedout	"timed out"

/*
 * An endpoint of a device in its configuration. io does one transfer:
 * at most Usbmaxio bytes to or from buf, which is the kernel's heap; with
 * a setup, a control transfer. It waits (error Eintr on a note, the
 * transfer then cancelled; Etimedout after ms, if that isn't 0) and gives how
 * many bytes moved, or error: Estalled; Ehungup once the device has gone.
 */
struct Uep {
	Ref	ref;		/* the device's, and each transfer's */
	Udev	*d;
	int	n;		/* its place in d->ep */
	int	iface;		/* whose it is; -1 for endpoint 0 */
	Uepdesc	desc;
	QLock	lk;		/* one transfer at a time; the rest */
	int	closed;
	u64	bytes;		/* moved */
	u64	errs;		/* transfers that failed */
	void	*aux;		/* the controller's */
};

struct Udev {
	Ref	ref;
	u32	no;		/* its directory in #u; 0 until it's listed there */
	Hci	*hc;
	Udev	*hub;		/* what it's plugged into; nil: the controller itself */
	int	port;		/* where */
	int	rootport;
	int	depth;		/* hubs on the way */
	u32	route;		/* their ports, 4 bits each (USB 3.2, 8.9) */
	int	speed;
	Udev	*tthub;		/* the high speed hub that translates for a slower device behind it */
	int	ttport;
	int	gone;
	uchar	ddesc[Ddevlen];
	uchar	*conf;		/* every configuration, one after another */
	int	nconf;		/* bytes */
	QLock	hublk;		/* what's attached to it and detached, one at a time */
	QLock	lk;		/* the rest */
	int	nport;		/* it's a hub, with this many; its TT's think time, and whether there's a TT a port */
	int	ttt, mtt;
	int	config;		/* 0: not configured */
	uchar	alt[Nualt];	/* each interface's setting */
	Uep	*ep[Nuep];
	void	*aux;		/* the controller's */
	Udev	*next;
};

/* a host controller. Its functions may sleep */
struct Hci {
	char	name[KNAMELEN];	/* xhci0 */
	int	nport;
	void	(*open)(Udev*);		/* give it an address, and endpoint 0. error() */
	void	(*close)(Udev*);	/* it has gone: transfers under way end, with Ehungup, and no more begin */
	void	(*release)(Udev*);	/* and the last of it, its endpoints closed */
	void	(*mps0)(Udev*);		/* endpoint 0's packets are ep[1]->desc.mps. error() */
	void	(*hub)(Udev*, int nport, int ttt, int mtt);	/* it's one. error() */
	void	(*epopen)(Uep*);	/* error() */
	void	(*epabort)(Uep*);	/* as close, for one endpoint */
	void	(*epclose)(Uep*);	/* after either. lk held */
	void	(*epreset)(Uep*);	/* its toggle, or sequence number, is 0 again. lk held. error() */
	long	(*io)(Uep*, uchar *setup, void *buf, long n, int in, u64 ms);	/* lk held */
	QLock	resetl;		/* held from the reset of a port till its device has its own address: they all begin at 0, which only xHCI tells apart */
	void	*ctlr;
	Hci	*next;
};

/* usb.c */
void	hciadd(Hci*);
Udev*	usbattach(Hci*, Udev *hub, int port, int speed);	/* something was plugged in there, its port reset, resetl held since: what it is, with a reference. error() */
Udev*	usbreset(Udev *hub, int port);	/* something was plugged into it: its port reset, and what it is, with a reference. error() */
void	usbportoff(Udev *hub, int port);	/* what's there answers no more */
void	usbdetach(Udev*);		/* it was unplugged */
Udev*	usbdev(u32 no);			/* with a reference, or nil */
Udev*	usbnext(u32 no);		/* the first after it: the same */
Udev*	usbchild(Udev *hub, int port);	/* what's plugged in there: the same */
void	usbput(Udev*);
Uep*	usbep(Udev*, int n);		/* with a reference; error if it has no such endpoint now */
void	usbepput(Uep*);
long	usbctl(Udev*, uchar *setup, void *buf);	/* a control transfer, buf the kernel's heap: bytes moved. error() */
long	usbio(Uep*, void *buf, long n, int in);
void	usbconfig(Udev*, int value);	/* error() */
void	usbalt(Udev*, int iface, int alt);	/* error() */
void	usbhub(Udev*, int nport, int ttt, int mtt);	/* error() */
Hci*	usbhcis(void);			/* the controllers */
char*	usbspeed(int);
int	usbspeednamed(char*);		/* -1 if it isn't one */
void	usbsetup(uchar *setup, int type, int req, int value, int index, int len);

/* devusb.c */
void	usbchanged(void);		/* there's a device more, or fewer */
