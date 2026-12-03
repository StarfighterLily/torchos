#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "usb.h"

/*
 * USB (docs/platforms.md, "USB"): the devices there are, found by a host
 * controller's driver at its own ports, or by usb/hub at a hub's, and
 * described here by asking them. Everything after that is done by programs
 * through #u (devusb.c).
 *
 * A device is on the list from when its descriptors have been read until
 * it's unplugged; its number is never used again. What's had of it after
 * that (an open file, a transfer) keeps the Udev, whose calls fail.
 *
 * Locks, outermost first: a device's lk (its configuration), an endpoint's
 * lk (a transfer). usbl is the list, and which endpoints a device has.
 * close, epabort: whoever is waiting for a transfer leaves, and only then is
 * its lock taken to be rid of the endpoint.
 */

enum {
	Maxconf	= 8,		/* configurations looked at */
};

static Lock usbl;
static Udev *devs;		/* in order of their numbers */
static int ndev;
static u32 lastno;
static Hci *hcis;

static char *speeds[] = {
	[Ufull] = "full", [Ulow] = "low", [Uhigh] = "high", [Usuper] = "super", "super+", "super+", [Umaxspeed] = "super+",
};

char*
usbspeed(int speed)
{
	return speed > 0 && speed < (int)nelem(speeds) ? speeds[speed] : "?";
}

int
usbspeednamed(char *s)
{
	for(int i = Ufull; i < (int)nelem(speeds); i++)
		if(strcmp(s, speeds[i]) == 0)
			return i;
	return -1;
}

/* at boot, before there are processes to look */
void
hciadd(Hci *h)
{
	Hci **l;

	for(l = &hcis; *l != nil; l = &(*l)->next)
		;
	*l = h;
}

Hci*
usbhcis(void)
{
	return hcis;
}

/* the first device ok says yes to, with a reference */
static Udev*
find(int (*ok)(Udev*, Udev*, u32), Udev *hub, u32 n)
{
	Udev *d;

	ilock(&usbl);
	for(d = devs; d != nil && !ok(d, hub, n); d = d->next)
		;
	if(d != nil)
		incref(&d->ref);
	iunlock(&usbl);
	return d;
}

static int
isno(Udev *d, Udev *hub, u32 no)
{
	USED(hub);
	return d->no == no;
}

static int
isafter(Udev *d, Udev *hub, u32 no)
{
	USED(hub);
	return d->no > no;
}

/* on hub's port n, or any of them if n is 0 */
static int
ison(Udev *d, Udev *hub, u32 n)
{
	return d->hub == hub && (n == 0 || d->port == (int)n);
}

Udev*
usbdev(u32 no)
{
	return find(isno, nil, no);
}

Udev*
usbnext(u32 no)
{
	return find(isafter, nil, no);
}

Udev*
usbchild(Udev *hub, int port)
{
	return find(ison, hub, port);
}

void
usbput(Udev *d)
{
	Udev *hub;

	for(; d != nil && decref(&d->ref) == 0; d = hub){
		hub = d->hub;
		free(d->conf);
		free(d);
	}
}

Uep*
usbep(Udev *d, int n)
{
	Uep *ep;

	int gone;

	ep = nil;
	ilock(&usbl);
	gone = d->gone;
	if(!gone && n > 0 && n < Nuep && (ep = d->ep[n]) != nil)
		incref(&ep->ref);
	iunlock(&usbl);
	if(gone)
		error(Ehungup);
	if(ep == nil)
		error("no such endpoint");
	return ep;
}

void
usbepput(Uep *ep)
{
	if(decref(&ep->ref) == 0)
		free(ep);
}

/* an endpoint for d, not among its endpoints yet */
static Uep*
newep(Udev *d, int n, int iface, Uepdesc *desc)
{
	Uep *ep;

	if((ep = malloc(sizeof *ep)) == nil)
		error(Enomem);
	ep->ref.ref = 1;
	ep->d = d;
	ep->n = n;
	ep->iface = iface;
	ep->desc = *desc;
	return ep;
}

static void
putinep(Udev *d, Uep *ep, int n)
{
	ilock(&usbl);
	d->ep[n] = ep;
	iunlock(&usbl);
}

/* d->lk held, or nobody knows of d: an endpoint of its taken away, whoever is using it having to leave */
static void
delep(Udev *d, int n)
{
	Uep *ep;

	if((ep = d->ep[n]) == nil)
		return;
	if(!d->gone)
		d->hc->epabort(ep);
	putinep(d, nil, n);
	qlock(&ep->lk);
	ep->closed = 1;
	d->hc->epclose(ep);
	qunlock(&ep->lk);
	usbepput(ep);
}

/* one transfer */
static long
io(Uep *ep, uchar *setup, void *buf, long n, int in, u64 ms)
{
	qlock(&ep->lk);
	if(waserror()){
		ep->errs++;
		up->psstate = nil;
		qunlock(&ep->lk);
		nexterror();
	}
	if(ep->closed || ep->d->gone)
		error(Ehungup);
	up->psstate = "Usb";
	n = ep->d->hc->io(ep, setup, buf, n, in, ms);
	ep->bytes += n;
	poperror();
	up->psstate = nil;
	qunlock(&ep->lk);
	return n;
}

/* the endpoint whose halt s clears, if it's one d has, locked and with a reference: error if a transfer is under way on it, which would be in doubt */
static Uep*
halted(Udev *d, uchar *s)
{
	Uep *h;
	int n;

	n = (s[4] & 15)*2 + (s[4]>>7);
	if(s[0] != (Rh2d|Rstd|Rep) || s[1] != Rclearfeature || (s[2] | s[3]<<8) != 0 || n < 2 || d->ep[n] == nil)
		return nil;
	h = usbep(d, n);
	if(!canqlock(&h->lk)){
		usbepput(h);
		error(Einuse);
	}
	return h;
}

long
usbio(Uep *ep, void *buf, long n, int in)
{
	return io(ep, nil, buf, n, in, 0);
}

long
usbctl(Udev *d, uchar *setup, void *buf)
{
	Uep *volatile ep, *volatile h;
	long n;

	ep = nil;
	h = halted(d, setup);
	if(waserror()){
		if(ep != nil)
			usbepput(ep);
		if(h != nil){
			qunlock(&h->lk);
			usbepput(h);
		}
		nexterror();
	}
	ep = usbep(d, 1);
	n = io(ep, setup, buf, setup[6] | setup[7]<<8, (setup[0] & Rd2h) != 0, Ctlms);
	/* a halt cleared: the device begins its packets at 0 again, and so does the controller */
	if(h != nil && !h->closed)
		d->hc->epreset(h);
	poperror();
	usbepput(ep);
	if(h != nil){
		qunlock(&h->lk);
		usbepput(h);
	}
	return n;
}

void
usbsetup(uchar *s, int type, int req, int value, int index, int len)
{
	s[0] = type;
	s[1] = req;
	s[2] = value;
	s[3] = value>>8;
	s[4] = index;
	s[5] = index>>8;
	s[6] = len;
	s[7] = len>>8;
}

/* n bytes of a descriptor of d's, all of them or error */
static void
getdesc(Udev *d, int type, int i, void *buf, long n)
{
	uchar s[8];

	usbsetup(s, Rd2h|Rstd|Rdev, Rgetdesc, type<<8 | i, 0, n);
	if(usbctl(d, s, buf) != n)
		error("usb: short descriptor");
}

/* the configurations' descriptors */
static void
getconfs(Udev *d)
{
	int len[Maxconf], i, n, total;
	uchar *b;

	n = d->ddesc[17];
	if(n > Maxconf)
		n = Maxconf;
	if((b = malloc(Usbmaxconf)) == nil)
		error(Enomem);
	if(waserror()){
		free(b);
		nexterror();
	}
	total = 0;
	for(i = 0; i < n; i++){
		getdesc(d, Dconfig, i, b, Dconflen);
		len[i] = b[2] | b[3]<<8;
		if(b[0] < Dconflen || b[1] != Dconfig || len[i] < Dconflen || len[i] > Usbmaxconf)
			error("usb: bad configuration descriptor");
		total += len[i];
	}
	if((d->conf = malloc(total + 1)) == nil)
		error(Enomem);
	for(i = 0; i < n; i++){
		getdesc(d, Dconfig, i, b, len[i]);
		if((b[2] | b[3]<<8) != len[i])
			error("usb: bad configuration descriptor");
		memmove(d->conf + d->nconf, b, len[i]);
		d->nconf += len[i];
	}
	poperror();
	free(b);
}

/* d has an address: what it is */
static void
describe(Udev *d)
{
	uchar *b;
	int mps;

	if((b = malloc(Ddevlen)) == nil)
		error(Enomem);
	if(waserror()){
		free(b);
		nexterror();
	}
	/* a full speed device's endpoint 0 may have packets of 8, 16, 32 or 64, which the first 8 bytes say */
	getdesc(d, Ddevice, 0, b, 8);
	if(b[1] != Ddevice)
		error("usb: bad device descriptor");
	mps = b[7];
	if(d->speed >= Usuper)
		mps = mps == 9 ? 512 : 0;	/* a power of two (USB 3.2, 9.6.1) */
	if(mps != 8 && mps != 16 && mps != 32 && mps != 64 && mps != 512)
		error("usb: bad packet size");
	if(mps != d->ep[1]->desc.mps){
		d->ep[1]->desc.mps = mps;
		d->hc->mps0(d);
	}
	getdesc(d, Ddevice, 0, b, Ddevlen);
	memmove(d->ddesc, b, Ddevlen);
	poperror();
	free(b);
	getconfs(d);
}

/* the controller has done with d, which has gone */
static void
teardown(Udev *d)
{
	int i;

	ilock(&usbl);
	d->gone = 1;
	iunlock(&usbl);
	d->hc->close(d);
	qlock(&d->lk);
	for(i = 0; i < Nuep; i++)
		delep(d, i);
	d->config = 0;
	d->hc->release(d);
	qunlock(&d->lk);
}

static Udev*
newdev(Hci *hc, Udev *hub, int port, int speed)
{
	static int mps[] = {[Ufull] = 8, [Ulow] = 8, [Uhigh] = 64, [Usuper] = 512, 512, 512, [Umaxspeed] = 512};
	Uepdesc desc;
	Udev *d;

	if(speed < Ufull || speed > Umaxspeed || port < 1 || port > Usbmaxport)
		error(Ebadarg);
	if((d = malloc(sizeof *d)) == nil)
		error(Enomem);
	d->ref.ref = 1;
	d->hc = hc;
	d->port = port;
	d->rootport = port;
	d->speed = speed;
	if(waserror()){
		usbput(d);
		nexterror();
	}
	if(hub != nil){
		d->depth = hub->depth + 1;
		if(d->depth > Usbmaxdepth)
			error("too many hubs in a row");
		incref(&hub->ref);
		d->hub = hub;
		d->rootport = hub->rootport;
		d->route = hub->route | (port > 15 ? 15U : (u32)port) << 4*hub->depth;
		if(speed < Uhigh && hub->speed == Uhigh){
			d->tthub = hub;
			d->ttport = port;
		}else if(speed < Uhigh){
			d->tthub = hub->tthub;
			d->ttport = hub->ttport;
		}
	}
	memset(&desc, 0, sizeof desc);
	desc.mps = mps[speed];
	d->ep[1] = newep(d, 1, -1, &desc);
	poperror();
	return d;
}

Udev*
usbattach(Hci *hc, Udev *hub, int port, int speed)
{
	Udev *d, **l;

	d = newdev(hc, hub, port, speed);
	if(waserror()){
		free(d->ep[1]);		/* nobody knows of it yet */
		usbput(d);
		nexterror();
	}
	hc->open(d);
	poperror();
	if(waserror()){
		teardown(d);
		usbput(d);
		nexterror();
	}
	describe(d);
	ilock(&usbl);
	if(ndev >= Usbmaxdev || (hub != nil && hub->gone)){
		iunlock(&usbl);
		error(hub != nil && hub->gone ? Ehungup : "too many devices");
	}
	d->no = ++lastno;
	for(l = &devs; *l != nil; l = &(*l)->next)
		;
	*l = d;
	ndev++;
	incref(&d->ref);	/* the list's */
	iunlock(&usbl);
	poperror();
	print("torch: usb %u: %04x/%04x %s, %s port %d\n", d->no, d->ddesc[8] | d->ddesc[9]<<8, d->ddesc[10] | d->ddesc[11]<<8,
		usbspeed(speed), hub != nil ? "hub" : hc->name, port);
	usbchanged();
	return d;
}

/*
 * A hub's port (USB 2.0, 11.24.2). It's the kernel that resets it, and not
 * the hub's driver, for resetl's sake: the drivers of two hubs know nothing
 * of each other.
 */
enum {
	Fcenable = 1,		/* PORT_ENABLE, PORT_RESET: the features, and the bits in the status */
	Fcreset	= 4,
	Fccreset = 20,		/* C_PORT_RESET; 16 fewer, in the change */
	Pconnect = 1<<0,
	Penable	= 1<<1,
	Plow	= 1<<9,
	Phigh	= 1<<10,
	Preset	= 1<<20,
	Rother	= 3,
	Rgetstatus = 0,
	Rsetfeature = 3,
	Hubresetms = 500,
	Hubpausems = 10,
	Hubrecoverms = 20,
};

static u32
portstatus(Udev *hub, int port, uchar *buf)
{
	uchar s[8];

	usbsetup(s, Rd2h|Rclass|Rother, Rgetstatus, 0, port, 4);
	if(usbctl(hub, s, buf) != 4)
		error("usb: short status");
	return buf[0] | buf[1]<<8 | buf[2]<<16 | (u32)buf[3]<<24;
}

static void
portfeature(Udev *hub, int port, int req, int feature)
{
	uchar s[8];

	usbsetup(s, Rh2d|Rclass|Rother, req, feature, port, 0);
	usbctl(hub, s, nil);
}

static int
resetport(Udev *hub, int port, uchar *buf)
{
	u32 v;
	int ms;

	portfeature(hub, port, Rsetfeature, Fcreset);
	for(ms = 0; ; ms += Hubpausems){
		waitms(Hubpausems);
		v = portstatus(hub, port, buf);
		if((v & Pconnect) == 0)
			error("nothing's there");
		if(v & Preset)
			break;
		if(ms >= Hubresetms)
			error("the port won't reset");
	}
	portfeature(hub, port, Rclearfeature, Fccreset);
	if((v & Penable) == 0)
		error("the port isn't enabled");
	waitms(Hubrecoverms);
	return v & Plow ? Ulow : v & Phigh ? Uhigh : Ufull;
}

/* as far as can be told: the hub may have gone */
void
usbportoff(Udev *hub, int port)
{
	if(waserror())
		return;
	portfeature(hub, port, Rclearfeature, Fcenable);
	poperror();
}

Udev*
usbreset(Udev *hub, int port)
{
	uchar *buf;
	Udev *d;

	if((buf = malloc(4)) == nil)
		error(Enomem);
	qlock(&hub->hc->resetl);
	if(waserror()){
		usbportoff(hub, port);	/* it isn't to answer at an address another may be given */
		qunlock(&hub->hc->resetl);
		free(buf);
		nexterror();
	}
	d = usbattach(hub->hc, hub, port, resetport(hub, port, buf));
	poperror();
	qunlock(&hub->hc->resetl);
	free(buf);
	return d;
}

void
usbdetach(Udev *d)
{
	Udev *c, **l;

	ilock(&usbl);
	for(l = &devs; *l != nil && *l != d; l = &(*l)->next)
		;
	if(*l == nil){
		iunlock(&usbl);		/* somebody else is at it */
		return;
	}
	*l = d->next;
	ndev--;
	d->gone = 1;
	iunlock(&usbl);
	usbchanged();
	while((c = usbchild(d, 0)) != nil){
		usbdetach(c);
		usbput(c);
	}
	teardown(d);
	print("torch: usb %u: gone\n", d->no);
	usbput(d);
}

/* the endpoints of interface i (-1: of all of them) as conf has them, the settings being alt: opened */
static void
openeps(Udev *d, const uchar *conf, int len, int i, uchar *alt)
{
	Uifdesc f;
	Uepdesc e;
	Uep *ep;
	int n;

	for(int j = 0; usbiface(conf, len, j, &f) == 0; j++){
		if((i >= 0 && f.no != i) || f.alt != (f.no < Nualt ? alt[f.no] : 0))
			continue;
		for(int k = 0; usbendpt(&f, k, &e) == 0; k++){
			n = e.addr*2 + e.in;
			if(e.type == Epctl || e.type == Episo || d->ep[n] != nil)
				continue;	/* nothing here drives them */
			if((e.type == Epbulk || d->speed < Uhigh) && e.mps > (d->speed >= Usuper ? 1024 : 512))
				continue;
			ep = newep(d, n, f.no, &e);
			if(waserror()){
				usbepput(ep);
				nexterror();
			}
			d->hc->epopen(ep);
			poperror();
			putinep(d, ep, n);
		}
	}
}

static void
closeeps(Udev *d, int iface)
{
	for(int n = 2; n < Nuep; n++)
		if(d->ep[n] != nil && (iface < 0 || d->ep[n]->iface == iface))
			delep(d, n);
}

static void
simple(Udev *d, int type, int req, int value, int index)
{
	uchar s[8];

	usbsetup(s, type, req, value, index, 0);
	usbctl(d, s, nil);
}

/* qunlock(&d->lk), a waserror's work; and its taking */
static void
devlock(Udev *d)
{
	qlock(&d->lk);
	if(d->gone){
		qunlock(&d->lk);
		error(Ehungup);
	}
}

/*
 * The configuration with that value; 0 is none. What it already is, it's
 * left as. If it can't be, the device has none.
 */
void
usbconfig(Udev *d, int value)
{
	const uchar *conf;
	int len;

	devlock(d);
	if(waserror()){
		qunlock(&d->lk);
		nexterror();
	}
	if(value != d->config){
		len = 0;
		conf = nil;
		if(value != 0 && (len = usbfindconf(d->conf, d->nconf, value, &conf)) < 0)
			error("no such configuration");
		d->config = 0;
		memset(d->alt, 0, sizeof d->alt);
		closeeps(d, -1);
		if(waserror()){
			closeeps(d, -1);
			nexterror();
		}
		if(len > 0)
			openeps(d, conf, len, -1, d->alt);
		simple(d, Rh2d|Rstd|Rdev, Rsetconf, value, 0);
		poperror();
		d->config = value;
	}
	poperror();
	qunlock(&d->lk);
}

/* one of them, changed: if it can't be, it's put back as it was, if that can be done */
static void
setalt(Udev *d, const uchar *conf, int len, int iface, int alt)
{
	char err[ERRMAX];
	int old;

	old = d->alt[iface];
	closeeps(d, iface);
	if(waserror()){
		kstrcpy(err, up->errstr, sizeof err);
		closeeps(d, iface);
		if(waserror())
			d->alt[iface] = Altunknown;	/* so that another try isn't thought needless */
		else{
			if(d->alt[iface] != old)
				simple(d, Rh2d|Rstd|Riface, Rsetiface, old, iface);
			d->alt[iface] = old;
			openeps(d, conf, len, iface, d->alt);
			poperror();
		}
		error(err);
	}
	simple(d, Rh2d|Rstd|Riface, Rsetiface, alt, iface);
	d->alt[iface] = alt;
	openeps(d, conf, len, iface, d->alt);
	poperror();
}

/* an interface of the configuration, as another of its settings */
void
usbalt(Udev *d, int iface, int alt)
{
	const uchar *conf;
	Uifdesc f;
	int len, i;

	devlock(d);
	if(waserror()){
		qunlock(&d->lk);
		nexterror();
	}
	if(d->config == 0 || (len = usbfindconf(d->conf, d->nconf, d->config, &conf)) < 0)
		error("not configured");
	for(i = 0; usbiface(conf, len, i, &f) == 0; i++)
		if(f.no == iface && f.alt == alt)
			break;
	if(iface >= Nualt || alt >= Altunknown || usbiface(conf, len, i, &f) < 0)
		error("no such interface setting");
	if(d->alt[iface] != alt)
		setalt(d, conf, len, iface, alt);
	poperror();
	qunlock(&d->lk);
}

/* it's a hub, so what's said to be attached to it can be reached */
void
usbhub(Udev *d, int nport, int ttt, int mtt)
{
	devlock(d);
	if(waserror()){
		qunlock(&d->lk);
		nexterror();
	}
	if(nport < 1 || nport > Usbmaxport || ttt < 0 || ttt > 3 || mtt < 0 || mtt > 1)
		error(Ebadarg);
	if(nport != d->nport || ttt != d->ttt || mtt != d->mtt){
		d->hc->hub(d, nport, ttt, mtt);
		d->nport = nport;
		d->ttt = ttt;
		d->mtt = mtt;
	}
	poperror();
	qunlock(&d->lk);
}
