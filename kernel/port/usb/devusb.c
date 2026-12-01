#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "usb.h"

/*
 * #u, USB (docs/platforms.md, "USB"; usb(3)): usb/, which holds ctl, what
 * there is; new, whose reads say what has been plugged in; and a directory
 * for each device, by number: ctl, its configuration; desc, its
 * descriptors as it gave them; wait, which ends when it's unplugged;
 * ep0, for control transfers; and a file for each other endpoint of its
 * configuration, ep1in, ep2out, one transfer to a read or a write.
 *
 * A control transfer is begun by writing its setup, 8 bytes, and after
 * them what goes to the device; what comes from it is had by reading
 * the same open file. Those that change what the kernel has to know of
 * (the address, the configuration, an interface's setting) are ctl's to do.
 */

enum {
	Qtop,
	Qusb,
	Qctl,
	Qnew,
	Qdev,
	Qdctl,
	Qdesc,
	Qwait,
	Qep,		/* and the endpoint's place in ep[] */

	Setuplen = 8,
	Replycommit = (Usbmaxctl >> PGSHIFT) + 1,	/* what an open ep0 may keep, in pages */
};

#define QID(no, t)	((u64)(no)<<8 | (t))
#define TYPE(path)	((int)((path) & 0xff))
#define NO(path)	((u32)((path)>>8))

/* an open ep0: what the last control transfer brought */
typedef struct Reply Reply;
struct Reply {
	QLock	lk;
	uchar	*b;
	long	n;
};

/* an open new: the last device it told of. An open wait: which it's waiting for */
typedef struct Watch Watch;
struct Watch {
	QLock	lk;
	Rendez	r;
	u32	no;
	Watch	*next;
};

static Lock watchl;
static Watch *watches;
static char genname[KNAMELEN];	/* what usbgen gives devdir, which keeps the pointer (nothing waits between: the big lock, and dirout) */

void
usbchanged(void)
{
	Watch *w;

	ilock(&watchl);
	for(w = watches; w != nil; w = w->next)
		wakeup(&w->r);
	iunlock(&watchl);
}

static void
mkqid(Qid *q, u64 path, int type)
{
	q->path = path;
	q->vers = 0;
	q->type = type;
}

/* the device whose file c is, with a reference */
static Udev*
chandev(Chan *c)
{
	Udev *d;

	if((d = usbdev(NO(c->qid.path))) == nil)
		error(Ehungup);
	return d;
}

static int
entry(Chan *c, u64 path, int type, char *name, u32 perm, Dir *dp)
{
	Qid q;

	mkqid(&q, path, type);
	if(name != genname)
		kstrcpy(genname, name, sizeof genname);
	devdir(c, q, genname, 0, eve, perm, dp);
	return 1;
}

static int
deventry(Chan *c, Udev *d, Dir *dp)
{
	snprint(genname, sizeof genname, "%u", d->no);
	return entry(c, QID(d->no, Qdev), QTDIR, genname, DMDIR|0555, dp);
}

/* entry i of the directory of d, whose endpoints may be changing: one that's there when it's looked at is */
static int
filegen(Chan *c, Udev *d, int i, Dir *dp)
{
	static u32 perm[] = {0220, 0440};
	int n;

	switch(i){
	case 0:
		return entry(c, QID(d->no, Qdctl), QTFILE, "ctl", 0660, dp);
	case 1:
		return entry(c, QID(d->no, Qdesc), QTFILE, "desc", 0440, dp);
	case 2:
		return entry(c, QID(d->no, Qwait), QTFILE, "wait", 0440, dp);
	case 3:
		return entry(c, QID(d->no, Qep+1), QTFILE, "ep0", 0660, dp);
	}
	if((n = i - 2) >= Nuep)
		return -1;
	if(d->ep[n] == nil)
		return 0;
	snprint(genname, sizeof genname, "ep%d%s", n/2, n & 1 ? "in" : "out");
	return entry(c, QID(d->no, Qep+n), QTFILE, genname, perm[n & 1], dp);
}

static int
usbgen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	Udev *d, *next;
	int t, r;

	USED(tab);
	USED(ntab);
	USED(name);
	t = TYPE(c->qid.path);
	if(i == DEVDOTDOT){
		if(t < Qctl)
			return entry(c, Qtop, QTDIR, "#u", DMDIR|0555, dp);
		if(t <= Qdev)
			return entry(c, Qusb, QTDIR, "usb", DMDIR|0555, dp);
		snprint(genname, sizeof genname, "%u", NO(c->qid.path));
		return entry(c, QID(NO(c->qid.path), Qdev), QTDIR, genname, DMDIR|0555, dp);
	}
	if(t == Qtop)
		return i > 0 || usbhcis() == nil ? -1 : entry(c, Qusb, QTDIR, "usb", DMDIR|0555, dp);
	if(t < Qdev){
		if(i == 0)
			return entry(c, Qctl, QTFILE, "ctl", 0660, dp);
		if(i == 1)
			return entry(c, Qnew, QTFILE, "new", 0440, dp);
		d = usbnext(0);
		for(i -= 2; d != nil && i > 0; i--){
			next = usbnext(d->no);
			usbput(d);
			d = next;
		}
	}else
		d = usbdev(NO(c->qid.path));
	if(d == nil)
		return -1;
	r = t < Qdev ? deventry(c, d, dp) : filegen(c, d, i, dp);
	usbput(d);
	return r;
}

static Chan*
usbdevattach(char *spec)
{
	return devattach('u', spec);
}

static Chan*
usbwalk(Chan *c, char *name)
{
	return devwalk(c, name, nil, 0, usbgen);
}

static int
usbstat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, nil, 0, usbgen);
}

static Chan*
usbopen(Chan *c, int omode)
{
	Watch *w;

	c = devopen(c, omode, nil, 0, usbgen);
	c->flag &= ~COPEN;	/* until there's nothing left to fail */
	switch(TYPE(c->qid.path)){
	case Qep+1:
		if(commit(Replycommit) < 0)
			error(Enomem);
		if((c->aux = malloc(sizeof(Reply))) == nil){
			uncommit(Replycommit);
			error(Enomem);
		}
		break;
	case Qnew:
	case Qwait:
		if((w = malloc(sizeof *w)) == nil)
			error(Enomem);
		w->no = NO(c->qid.path);	/* new's is 0 */
		c->aux = w;
		ilock(&watchl);
		w->next = watches;
		watches = w;
		iunlock(&watchl);
		break;
	}
	c->flag |= COPEN;
	return c;
}

static void
usbclose(Chan *c)
{
	Watch **l;
	Reply *r;

	if(!(c->flag & COPEN))
		return;
	switch(TYPE(c->qid.path)){
	case Qep+1:
		r = c->aux;
		free(r->b);
		free(r);
		uncommit(Replycommit);
		break;
	case Qnew:
	case Qwait:
		ilock(&watchl);
		for(l = &watches; *l != c->aux; l = &(*l)->next)
			;
		*l = (*l)->next;
		iunlock(&watchl);
		free(c->aux);
		break;
	}
}

static int
isnew(void *a)
{
	Udev *d;

	d = usbnext(((Watch*)a)->no);
	if(d == nil)
		return 0;
	usbput(d);
	return 1;
}

static int
isgone(void *a)
{
	Udev *d;

	d = usbdev(((Watch*)a)->no);
	if(d == nil)
		return 1;
	usbput(d);
	return 0;
}

/* nothing, once the device has gone */
static long
waitread(Watch *w)
{
	qlock(&w->lk);
	if(waserror()){
		up->psstate = nil;
		qunlock(&w->lk);
		nexterror();
	}
	up->psstate = "Usb";
	while(!isgone(w))
		sleep(&w->r, isgone, w);
	up->psstate = nil;
	poperror();
	qunlock(&w->lk);
	return 0;
}

/* the number of a device it hasn't told of, waiting for one */
static long
newread(Watch *w, void *buf, long n)
{
	char tmp[16];
	Udev *d;
	u32 no;

	if(n < 12)
		error(Ebadarg);		/* not after taking a number there's no room for */
	qlock(&w->lk);
	if(waserror()){
		up->psstate = nil;
		qunlock(&w->lk);
		nexterror();
	}
	up->psstate = "Usb";
	while((d = usbnext(w->no)) == nil)
		sleep(&w->r, isnew, w);
	up->psstate = nil;
	no = w->no = d->no;
	usbput(d);
	poperror();
	qunlock(&w->lk);
	snprint(tmp, sizeof tmp, "%u\n", no);
	memmove(buf, tmp, strlen(tmp));
	return strlen(tmp);
}

/* the controllers, and a line for each device */
static long
topread(Chan *c, void *buf, long n, vlong off)
{
	enum { Linesize = 96 };
	char *s;
	Udev *d, *next;
	Hci *h;
	long r;
	int k, size;

	size = (Usbmaxdev + 16) * Linesize;
	if((s = malloc(size)) == nil)
		error(Enomem);
	if(waserror()){
		free(s);
		nexterror();
	}
	k = 0;
	for(h = usbhcis(); h != nil && k < size - Linesize; h = h->next)
		k += snprint(s+k, size - k, "# %s %d ports\n", h->name, h->nport);
	for(d = usbnext(0); d != nil; d = next){
		if(k < size - Linesize)
			k += snprint(s+k, size - k, "# %u %04x/%04x %s %s", d->no, d->ddesc[8] | d->ddesc[9]<<8, d->ddesc[10] | d->ddesc[11]<<8,
				usbspeed(d->speed), d->hc->name);
		if(d->hub != nil && k < size - Linesize)
			k += snprint(s+k, size - k, " hub %u", d->hub->no);
		if(k < size - Linesize)
			k += snprint(s+k, size - k, " port %d\n", d->port);
		next = usbnext(d->no);
		usbput(d);
	}
	r = ctlread(c, buf, n, off, s, "");
	poperror();
	free(s);
	return r;
}

/* an endpoint as a line of its device's ctl */
static int
epline(char *s, int n, Uep *ep)
{
	static char *types[] = {"control", "iso", "bulk", "interrupt"};

	return snprint(s, n, "# ep%d%s interface %d %s %d bytes %llu errors %llu\n", ep->n/2, ep->n & 1 ? "in" : "out",
		ep->iface, types[ep->desc.type], ep->desc.mps, ep->bytes, ep->errs);
}

static long
dctlread(Chan *c, Udev *d, void *buf, long n, vlong off)
{
	enum { Size = 64 * (Nuep + 8) + 16 * Nualt };
	char *s;
	long r;
	int k, i;

	if((s = malloc(Size)) == nil)
		error(Enomem);
	if(waserror()){
		free(s);
		nexterror();
	}
	k = snprint(s, Size, "# %04x/%04x class %d.%d.%d %s\n", d->ddesc[8] | d->ddesc[9]<<8, d->ddesc[10] | d->ddesc[11]<<8,
		d->ddesc[4], d->ddesc[5], d->ddesc[6], usbspeed(d->speed));
	qlock(&d->lk);
	k += snprint(s+k, Size - k, "config %d\n", d->config);
	for(i = 0; i < Nualt; i++)
		if(d->alt[i] != 0 && d->alt[i] != Altunknown)
			k += snprint(s+k, Size - k, "alt %d %d\n", i, d->alt[i]);
	if(d->nport != 0)
		k += snprint(s+k, Size - k, "hub %d %d %d\n", d->nport, d->ttt, d->mtt);
	for(i = 2; i < Nuep; i++)
		if(d->ep[i] != nil && k < Size)
			k += epline(s+k, Size - k, d->ep[i]);
	qunlock(&d->lk);
	r = ctlread(c, buf, n, off, s, "config value\nalt interface setting\nhub ports ttt mtt\nattach port speed\ndetach port\n");
	poperror();
	free(s);
	return r;
}

static long
descread(Udev *d, uchar *buf, long n, vlong off)
{
	long k, w;

	if(off < 0 || off >= Ddevlen + d->nconf)
		return 0;
	if(n > Ddevlen + d->nconf - off)
		n = Ddevlen + d->nconf - off;
	for(k = 0; k < n; k += w){
		if(off + k < Ddevlen){
			w = Ddevlen - (off + k);
			w = w < n - k ? w : n - k;
			memmove(buf + k, d->ddesc + off + k, w);
		}else{
			w = n - k;
			memmove(buf + k, d->conf + off + k - Ddevlen, w);
		}
	}
	return n;
}

/*
 * A transfer from an endpoint: whole packets, so that none is cut. One to
 * a report, from an interrupt endpoint; from a bulk one, until a short
 * packet, or n.
 */
static long
epread(Udev *d, int i, void *buf, long n)
{
	uchar *volatile b;
	Uep *ep;

	ep = usbep(d, i);
	b = nil;
	if(waserror()){
		free(b);
		usbepput(ep);
		nexterror();
	}
	if(n < ep->desc.mps)
		errorf("read of less than a packet, %d", ep->desc.mps);
	if(n > Usbmaxio)
		n = Usbmaxio;
	n = ep->desc.type == Epintr ? ep->desc.mps : n - n % ep->desc.mps;
	if((b = malloc(n)) == nil)
		error(Enomem);
	n = usbio(ep, b, n, 1);
	memmove(buf, b, n);
	poperror();
	free(b);
	usbepput(ep);
	return n;
}

static long
epwrite(Udev *d, int i, void *buf, long n)
{
	uchar *volatile b;
	long k, w;
	Uep *ep;

	ep = usbep(d, i);
	b = nil;
	if(waserror()){
		free(b);
		usbepput(ep);
		nexterror();
	}
	if((b = malloc(n < Usbmaxio ? n + 1 : Usbmaxio)) == nil)
		error(Enomem);
	k = 0;
	do{
		w = n - k < Usbmaxio ? n - k : Usbmaxio;
		memmove(b, (uchar*)buf + k, w);
		usbio(ep, b, w, 0);
		k += w;
	}while(k < n);		/* a write of nothing is a packet of nothing */
	poperror();
	free(b);
	usbepput(ep);
	return n;
}

static int
kernels(uchar *s)
{
	return (s[0] & (3<<5)) == Rstd && (s[1] == Rsetaddr || s[1] == Rsetconf || s[1] == Rsetiface);
}

static long
ctlxfer(Udev *d, Reply *r, uchar *buf, long n)
{
	uchar s[Setuplen], *b;
	long len, got;

	if(n < Setuplen)
		error(Ebadarg);
	memmove(s, buf, Setuplen);
	len = s[6] | s[7]<<8;
	if(len > Usbmaxctl || n != (s[0] & Rd2h ? Setuplen : Setuplen + len))
		error(Ebadarg);
	if(kernels(s))
		error("that's for ctl to do");
	if((b = malloc(len > 0 ? len : 1)) == nil)
		error(Enomem);
	if(waserror()){
		free(b);
		nexterror();
	}
	if(!(s[0] & Rd2h))
		memmove(b, buf + Setuplen, len);
	got = usbctl(d, s, b);
	poperror();
	qlock(&r->lk);
	free(r->b);
	r->b = b;
	r->n = s[0] & Rd2h ? got : 0;
	qunlock(&r->lk);
	return n;
}

/* what the last transfer brought, once */
static long
replyread(Reply *r, void *buf, long n)
{
	uchar *b;

	qlock(&r->lk);
	b = r->b;
	if(n > r->n)
		n = r->n;
	r->b = nil;
	r->n = 0;
	qunlock(&r->lk);
	if(waserror()){
		free(b);
		nexterror();
	}
	memmove(buf, b, n);
	poperror();
	free(b);
	return n;
}

static long
usbread(Chan *c, void *buf, long n, vlong off)
{
	Udev *d;
	int t;

	if(c->qid.type & QTDIR)
		return devdirread(c, buf, n, nil, 0, usbgen);
	t = TYPE(c->qid.path);
	if(t == Qctl)
		return topread(c, buf, n, off);
	if(t == Qnew)
		return newread(c->aux, buf, n);
	if(t == Qwait)
		return waitread(c->aux);
	d = chandev(c);
	if(waserror()){
		usbput(d);
		nexterror();
	}
	if(t == Qdctl)
		n = dctlread(c, d, buf, n, off);
	else if(t == Qdesc)
		n = descread(d, buf, n, off);
	else if(t == Qep+1)
		n = replyread(c->aux, buf, n);
	else
		n = epread(d, t - Qep, buf, n);
	poperror();
	usbput(d);
	return n;
}

/* a small number in decimal: error if it isn't one */
static int
number(char *s)
{
	int v;

	if(*s == 0)
		error(Ebadarg);
	for(v = 0; *s != 0; s++){
		if(*s < '0' || *s > '9' || v > 255)
			errorf("bad number: %s", s);
		v = v*10 + (*s - '0');
	}
	return v;
}

/* what's plugged into port of the hub d */
static void
attach(Udev *d, int port, int speed)
{
	Udev *c;

	if(d->nport == 0)
		error("not a hub");
	if(port < 1 || port > d->nport || speed < 0)
		error(Ebadarg);
	qlock(&d->hublk);
	if(waserror()){
		qunlock(&d->hublk);
		nexterror();
	}
	if((c = usbchild(d, port)) != nil){
		usbdetach(c);	/* it was unplugged too fast to be seen */
		usbput(c);
	}
	usbput(usbattach(d->hc, d, port, speed));
	poperror();
	qunlock(&d->hublk);
}

static void
detach(Udev *d, int port)
{
	Udev *c;

	if(port < 1)
		error(Ebadarg);
	qlock(&d->hublk);
	if((c = usbchild(d, port)) != nil){
		usbdetach(c);
		usbput(c);
	}
	qunlock(&d->hublk);
	if(c == nil)
		error("nothing's there");
}

static void
dctl(void *arg, int nf, char **f, char *line)
{
	Udev *d;

	d = arg;
	if(nf == 2 && strcmp(f[0], "config") == 0)
		usbconfig(d, number(f[1]));
	else if(nf == 3 && strcmp(f[0], "alt") == 0)
		usbalt(d, number(f[1]), number(f[2]));
	else if(nf == 4 && strcmp(f[0], "hub") == 0)
		usbhub(d, number(f[1]), number(f[2]), number(f[3]));
	else if(nf == 3 && strcmp(f[0], "attach") == 0)
		attach(d, number(f[1]), usbspeednamed(f[2]));
	else if(nf == 2 && strcmp(f[0], "detach") == 0)
		detach(d, number(f[1]));
	else
		errorf("unknown control message: %s", line);
}

static void
topctl(void *arg, int nf, char **f, char *line)
{
	USED(arg);
	USED(nf);
	USED(f);
	errorf("unknown control message: %s", line);
}

static long
usbwrite(Chan *c, void *buf, long n, vlong off)
{
	Udev *d;
	int t;

	USED(off);
	t = TYPE(c->qid.path);
	if(c->qid.type & QTDIR)
		error(Eisdir);
	if(t == Qctl){
		ctlwrite(c, buf, n, topctl, nil);
		return n;
	}
	d = chandev(c);
	if(waserror()){
		usbput(d);
		nexterror();
	}
	if(t == Qdctl)
		ctlwrite(c, buf, n, dctl, d);
	else if(t == Qep+1)
		n = ctlxfer(d, c->aux, buf, n);
	else if(t >= Qep)
		n = epwrite(d, t - Qep, buf, n);
	else
		error(Eperm);
	poperror();
	usbput(d);
	return n;
}

Dev usbdevtab = {
	.dc = 'u',
	.name = "usb",
	.attach = usbdevattach,
	.walk = usbwalk,
	.stat = usbstat,
	.open = usbopen,
	.create = devcreate,
	.close = usbclose,
	.read = usbread,
	.write = usbwrite,
	.remove = devremove,
	.wstat = devwstat,
};
