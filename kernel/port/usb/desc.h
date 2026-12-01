/*
 * desc.h: USB descriptors (Universal Serial Bus Specification 2.0, 9.6;
 * USB 3.2, 9.6), what devices say they are. Shared by the kernel (#u) and
 * libusb, and built for the host's test: nothing here knows either.
 * Devices are believed in nothing: every length is checked.
 */

enum {
	/* bDescriptorType (9.4, table 9-5; the class ones are CDC's and HID's) */
	Ddevice		= 1,
	Dconfig		= 2,
	Dstring		= 3,
	Dinterface	= 4,
	Dendpoint	= 5,
	Dhid		= 0x21,
	Dreport		= 0x22,
	Dcsinterface	= 0x24,
	Dhub		= 0x29,
	Dsscompanion	= 0x30,

	Ddevlen		= 18,
	Dconflen	= 9,
	Diflen		= 9,
	Deplen		= 7,

	/* an endpoint's type: the low bits of bmAttributes */
	Epctl	= 0,
	Episo		= 1,
	Epbulk		= 2,
	Epintr		= 3,
};

/* an interface in one of its alternate settings, and where its bytes are: its own descriptor and what follows, up to the next */
typedef struct Uifdesc Uifdesc;
struct Uifdesc {
	int	no, alt;
	int	class, sub, proto;
	int	str;			/* the string that names it, or 0 */
	const unsigned char *p, *e;
};

typedef struct Uepdesc Uepdesc;
struct Uepdesc {
	int	addr;			/* its number, 1 to 15 */
	int	in;
	int	type;			/* Epctl... */
	int	mps;			/* the largest packet */
	int	mult;			/* packets more in a microframe (high speed) */
	int	interval;		/* bInterval */
	int	burst;			/* SuperSpeed: packets more in a burst */
	int	esit;			/* and bytes in a service interval; else 0 */
};

int	usbdesclen(const unsigned char *p, const unsigned char *e);	/* of the descriptor at p, before e; 0 if it isn't one */
int	usbfindconf(const unsigned char *d, int n, int value, const unsigned char **conf);	/* the configuration with that value, of n bytes of them one after another: its length, or -1. Value -1: the first */
int	usbiface(const unsigned char *conf, int n, int i, Uifdesc*);	/* a configuration's i'th interface setting: -1 past the last */
int	usbendpt(Uifdesc*, int i, Uepdesc*);	/* its i'th endpoint that makes sense: -1 past the last */
