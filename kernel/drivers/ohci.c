#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "usb.h"

/*
 * OHCI, a host controller of USB 1's ("Open Host Controller Interface
 * Specification for USB", release 1.0a; section numbers are its): full and
 * low speed. On AMD's chipsets it's the companion of an EHCI (ehci.c), which
 * gives it the ports that have such a device in them.
 *
 * The controller is given work in memory. Each endpoint has a descriptor
 * (ED), on one of three kinds of list: the control one, the bulk one, and a
 * tree for interrupts that's gone down each millisecond from one of 32
 * leaves, so that an endpoint is come to every 1, 2, 4... 32 of them. From
 * an ED hang transfer descriptors (TDs), from its head up to its tail, which
 * is never done: it's where the next will be put. The tail is moved by the
 * driver and the head by the controller, which may write back at any time
 * what it read a while ago: so the driver writes a head only once the ED is
 * halted, or has been told to be skipped and the frame's end waited for.
 * An endpoint's TDs are a ring, gone round.
 *
 * One transfer is under way on an endpoint at a time (usb.c sees to it).
 *
 * The controller reaches memory below 4 GB alone, so all of this is there,
 * and a transfer's data is copied to and from a buffer there.
 *
 * c->l guards the EDs and what's become of them; c->schedl the lists.
 */

enum {
	/* registers (7) */
	Control	= 0x04,
	Cmdstatus = 0x08,
	Intstatus = 0x0c,
	Intenable = 0x10,
	Intdisable = 0x14,
	Hcca	= 0x18,
	Ctlhead	= 0x20,
	Ctlcur	= 0x24,
	Bulkhead = 0x28,
	Bulkcur	= 0x2c,
	Fminterval = 0x34,
	Periodicstart = 0x40,
	Rhdesca	= 0x48,
	Rhstatus = 0x50,
	Rhport	= 0x54,

	/* Control */
	Cbsr	= 3<<0,		/* four control transfers for each bulk one */
	Ple	= 1<<2,		/* the periodic list is on */
	Cle	= 1<<4,		/* the control one */
	Ble	= 1<<5,		/* the bulk one */
	Hcfs	= 3<<6,		/* what the bus is doing: 0 being reset */
	Operational = 2<<6,
	Ir	= 1<<8,		/* interrupts are the firmware's SMIs */

	/* Cmdstatus */
	Hcr	= 1<<0,		/* reset the controller */
	Clf	= 1<<1,		/* there's something on the control list */
	Blf	= 1<<2,
	Ocr	= 1<<3,		/* the firmware's to give it up */

	/* Intstatus and the others */
	Wdh	= 1<<1,		/* something's done */
	Ue	= 1<<4,		/* it has failed */
	Rhsc	= 1<<6,		/* a port has changed */
	Mie	= 1<<31,

	/* Rhdesca, Rhstatus */
	Nports	= 0xff,
	Lpsc	= 1<<16,	/* power to all the ports */

	/* Rhport, read; and written, what each does */
	Ccs	= 1<<0,
	Pes	= 1<<1,
	Prs	= 1<<4,		/* written: reset it */
	Pps	= 1<<8,		/* written: power */
	Lsda	= 1<<9,		/* a low speed device */
	Csc	= 1<<16,
	Pesc	= 1<<17,
	Prsc	= 1<<20,
	Changes	= 0x1f<<16,

	/* an ED (4.2) */
	Eout	= 1<<11,	/* 0: as the TD says */
	Ein	= 2<<11,
	Elow	= 1<<13,
	Eskip	= 1<<14,
	Emps	= 16,
	Halted	= 1<<0,		/* in head */
	Carry	= 1<<1,		/* its toggle */

	/* a TD (4.3.1) */
	Tround	= 1<<18,	/* less than was asked for is no error */
	Tsetup	= 0<<19,
	Tout	= 1<<19,
	Tin	= 2<<19,
	Tquiet	= 7<<21,	/* no interrupt */
	Tdata0	= 2<<24,
	Tdata1	= 3<<24,
	Tcc	= 28,
	Notdone	= 15,

	/* condition codes (4.3.3) */
	Ccok	= 0,
	Ccstall	= 4,
	Ccover	= 8,

	/* how a transfer ended */
	Cok	= 0,
	Cstall,
	Cbabble,
	Cerror,
	Cgone,

	Bitframe = 0x2edf,	/* bit times in a frame, less one */
	Pstart	= 0x2a2f,	/* the periodic list is begun when so many are left: nine tenths */

	Nlevel	= 6,		/* of the tree: 1<<n milliseconds */
	Nleaf	= 32,
	Ntd	= 8,
	Maxpkts	= 32,		/* in a TD: QEMU's gives up on one longer, taking it for a loop */
	Setupoff = 256,		/* in an endpoint's page: past its ED and TDs */
	Maxport	= 15,
	Maxaddr	= 127,
	Regsize	= 0x1000,

	Setaddrms = 10,		/* USB 2.0, 9.2.6.3 */
	Startms	= 250,
	Handoffms = 1000,
	Busresetms = 50,
	Settlems = 100,		/* a new device's power (USB 2.0, 7.1.7.3) */
	Bouncems = 1000,
	Resetms	= 50,		/* a root port's (7.1.7.5), of which the controller does 10 at a time */
	Onems	= 100,		/* for one of those */
	Recoverms = 10,
	Forget	= 3,		/* ms: an ED told to be skipped has been, by the frame after the next */
	Pollms	= 10,
	Idlems	= 1000,
	Attempts = 3,
};

typedef struct Ed Ed;
struct Ed {
	volatile u32	ctl;
	volatile u32	tail;
	volatile u32	head;
	volatile u32	next;
};

typedef struct Td Td;
struct Td {
	volatile u32	ctl;
	volatile u32	cur;
	volatile u32	next;
	volatile u32	end;
};

typedef struct Oep Oep;
typedef struct Odev Odev;
typedef struct Ohci Ohci;

struct Oep {
	Page	*pg;		/* its ED, TDs and setup packet */
	Page	*data;
	Ed	*ed;
	Td	*td[Ntd];
	int	max;		/* bytes at once */
	int	type;		/* Epctl... */
	int	port;		/* the root's that it's behind */
	int	level, leaf;	/* where it is in the tree */
	int	linked;
	Oep	*next;		/* on its list: the EDs' own order */

	/* c->l */
	Oep	*bnext;		/* busy */
	int	busy;
	int	closed;
	int	lost;		/* what it's of is in a port that says it has been unplugged */
	int	pos;		/* the TD that's the tail when it's idle: where a transfer begins */
	int	n;		/* TDs under way */
	int	first;		/* the one whose bytes count */
	long	want, got;
	int	done;
	int	code;
	Rendez	rz;
};

struct Odev {
	int	addr;
	int	gone;
};

struct Ohci {
	Hci	hci;
	Pcidev	*pci;
	volatile u8 *r;
	int	intr;
	int	dead;
	Timer	poll;
	int	portevent;
	Rendez	portr;
	Udev	*dev[Maxport+1];
	int	bad[Maxport+1];

	QLock	addrl;		/* addr */
	uchar	addr[Maxaddr+1];

	QLock	schedl;
	Page	*pg;		/* the HCCA and the lists' heads */
	Oep	ctl, bulk;	/* the heads: only ed and next are used */
	Oep	tree[2*Nleaf - 1];
	int	load[Nleaf];

	Lock	l;
	Oep	*busy;
};

static u32
r32(Ohci *c, int off)
{
	return *(volatile u32*)(c->r + off);
}

static void
w32(Ohci *c, int off, u32 v)
{
	*(volatile u32*)(c->r + off) = v;
}

static u32
pa32(void *v)
{
	return PADDR(v);
}

/* a transfer has ended. c->l held */
static void
finish(Ohci *c, Oep *x, int code)
{
	Oep **l;

	for(l = &c->busy; *l != nil && *l != x; l = &(*l)->bnext)
		;
	if(*l != nil)
		*l = x->bnext;
	x->busy = 0;
	x->pos = (x->pos + x->n) % Ntd;
	x->code = code;
	x->done = 1;
	wakeup(&x->rz);
}

/* has it? The controller takes each TD off its ED as it's done with, halting the ED at one that failed. c->l held */
static void
look(Ohci *c, Oep *x)
{
	u32 head, cc;
	Td *t;
	int i;

	head = x->ed->head;
	if((head & ~15U) != x->ed->tail && (head & Halted) == 0)
		return;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	for(i = 0; i < x->n; i++){
		t = x->td[(x->pos + i) % Ntd];
		cc = t->ctl>>Tcc;
		if(cc >= Notdone - 1)
			break;
		if(i == x->first)
			x->got = t->cur == 0 ? x->want : x->want - (long)(t->end - t->cur + 1);
		if(cc != Ccok){
			finish(c, x, cc == Ccstall ? Cstall : cc == Ccover ? Cbabble : Cerror);
			return;
		}
	}
	finish(c, x, i == x->n ? Cok : Cerror);
}

static void
lookall(Ohci *c)
{
	Oep *x, *next;

	ilock(&c->l);
	for(x = c->busy; x != nil; x = next){
		next = x->bnext;
		look(c, x);
	}
	iunlock(&c->l);
}

static u32
portstatus(Ohci *c, int p)
{
	return r32(c, Rhport + 4*(p-1));
}

/*
 * Transfers to what has been unplugged: their waiters are told, and stop
 * them. A real controller says soon that nothing answers; QEMU's never
 * does, and the process that looks at the ports is often who's waiting.
 */
static void
lost(Ohci *c)
{
	Oep *x;

	ilock(&c->l);
	for(x = c->busy; x != nil; x = x->bnext)
		if((portstatus(c, x->port) & (Ccs|Csc)) != Ccs){
			x->lost = 1;
			wakeup(&x->rz);
		}
	iunlock(&c->l);
}

/* beyond use: nothing more is asked of it, and it's kept from memory, which is about to be given back */
static void
failed(Ohci *c)
{
	w32(c, Control, 0);
	pcimaster(c->pci, 0);
	ilock(&c->l);
	if(!c->dead)
		c->dead = 1;
	while(c->busy != nil)
		finish(c, c->busy, Cgone);
	iunlock(&c->l);
	c->portevent = 1;
	wakeup(&c->portr);
}

static void
service(Ohci *c)
{
	u32 s;

	s = r32(c, Intstatus);
	if(s == ~0U){
		failed(c);
		return;
	}
	s &= Wdh|Ue|Rhsc;
	if(s == 0)
		return;
	w32(c, Intstatus, s);
	r32(c, Intstatus);		/* a shared line is to be let go of before the handler's done: the write has arrived */
	if(s & Ue){
		failed(c);
		return;
	}
	if(s & Wdh)
		lookall(c);
	if(s & Rhsc){
		/* it's said again and again while a port's change is there: not till that has been seen to */
		w32(c, Intdisable, Rhsc);
		lost(c);
		c->portevent = 1;
		wakeup(&c->portr);
	}
}

static void
intr(Ureg *u, void *a)
{
	USED(u);
	service(a);
}

static void
polled(void *a)
{
	Ohci *c;

	c = a;
	service(c);
	c->poll.when = archns() + (u64)Pollms*1000000;
	timeradd(&c->poll);
}

static Oep*
listof(Ohci *c, Oep *x)
{
	return x->type == Epctl ? &c->ctl : x->type == Epbulk ? &c->bulk : &c->tree[(1<<x->level) - 1 + x->leaf];
}

/* schedl held: on its list, after the head */
static void
linkin(Ohci *c, Oep *x)
{
	Oep *h;

	h = listof(c, x);
	x->next = h->next;
	x->ed->next = h->ed->next;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	h->ed->next = pa32(x->ed);
	h->next = x;
	x->linked = 1;
}

/* schedl held: off it, and forgotten. The control and bulk lists are stopped meanwhile: the controller may be in the middle of one (5.2.7.1.3) */
static void
unlink(Ohci *c, Oep *x)
{
	u32 en;
	Oep *h;

	if(!x->linked)
		return;
	x->linked = 0;
	en = x->type == Epctl ? Cle : x->type == Epbulk ? Ble : 0;
	x->ed->ctl |= Eskip;
	if(en != 0)
		w32(c, Control, r32(c, Control) & ~en);
	if(!c->dead)
		waitms(Forget);
	for(h = listof(c, x); h->next != nil && h->next != x; h = h->next)
		;
	if(h->next != nil){
		h->next = x->next;
		h->ed->next = x->ed->next;
	}
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if(en != 0){
		w32(c, x->type == Epctl ? Ctlcur : Bulkcur, 0);
		w32(c, Control, r32(c, Control) | en);
		w32(c, Cmdstatus, x->type == Epctl ? Clf : Blf);
	}else if(!c->dead)
		waitms(Forget);
}

/*
 * The transfer under way on it stopped, if it hasn't ended by itself
 * meanwhile, and the ED ready for another; if code isn't Cok, whoever waits
 * for it hears.
 */
static void
stop(Ohci *c, Oep *x, int code)
{
	qlock(&c->schedl);
	if(x->busy){
		x->ed->ctl |= Eskip;
		if(!c->dead)
			waitms(Forget);
		ilock(&c->l);
		if(x->busy)
			look(c, x);
		if(x->busy){
			finish(c, x, code);
			if(code == Cok)
				x->done = 0;
		}
		x->ed->head = x->ed->tail | (x->ed->head & Carry);
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		x->ed->ctl &= ~Eskip;
		iunlock(&c->l);
	}
	qunlock(&c->schedl);
}

static void
fill(Oep *x, int i, u32 ctl, u32 pa, long n)
{
	Td *t;

	i = (x->pos + i) % Ntd;
	t = x->td[i];
	t->ctl = ctl | (u32)Notdone<<Tcc;
	t->cur = n > 0 ? pa : 0;
	t->end = n > 0 ? pa + n - 1 : 0;
	t->next = pa32(x->td[(i + 1) % Ntd]);
}

/* put on its ED, and begun. c->l held */
static void
start(Ohci *c, Oep *x, uchar *s, long n, int in)
{
	uchar *sp;
	u32 data;

	data = pagepa(x->data);
	x->want = n;
	x->got = 0;
	x->done = 0;
	x->lost = (portstatus(c, x->port) & (Ccs|Csc)) != Ccs;
	x->first = 0;
	x->n = 0;
	if(s == nil)
		fill(x, x->n++, (in ? Tin|Tround : Tout), data, n);	/* the toggle is the ED's */
	else{
		sp = (uchar*)x->ed + Setupoff;
		memmove(sp, s, 8);
		fill(x, x->n++, Tsetup|Tdata0|Tquiet, pa32(sp), 8);
		if(n > 0){
			x->first = x->n;
			fill(x, x->n++, (in ? Tin|Tround : Tout)|Tdata1|Tquiet, data, n);
		}
		fill(x, x->n++, (n > 0 && in ? Tout : Tin)|Tdata1, 0, 0);
		if(n == 0)
			x->first = Ntd;		/* none */
	}
	x->busy = 1;
	x->bnext = c->busy;
	c->busy = x;
	if(x->ed->head & Halted)
		x->ed->head = x->ed->tail | (x->ed->head & Carry);	/* the last failed */
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	x->ed->tail = pa32(x->td[(x->pos + x->n) % Ntd]);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if(x->type == Epctl)
		w32(c, Cmdstatus, Clf);
	else if(x->type == Epbulk)
		w32(c, Cmdstatus, Blf);
}

static int
xdone(void *a)
{
	Oep *x;

	x = a;
	return x->done || x->lost;
}

/* as much of a transfer as goes at once */
static long
one(Ohci *c, Odev *d, Oep *x, uchar *s, long n, int in, u64 ms)
{
	ilock(&c->l);
	if(d->gone || x->closed || c->dead){
		iunlock(&c->l);
		error(Ehungup);
	}
	start(c, x, s, n, in);
	iunlock(&c->l);
	if(waserror()){
		stop(c, x, Cok);
		if(!x->done)
			nexterror();
		/* it ended as it was being stopped: the note's remembered by whoever posted it, and this is its answer */
	}else{
		if(ms != 0)
			tsleep(&x->rz, xdone, x, ms);
		else
			sleep(&x->rz, xdone, x);
		poperror();
		if(!x->done){
			stop(c, x, Cok);
			if(!x->done)
				error(x->lost ? Ehungup : Etimedout);
		}
	}
	switch(x->code){
	case Cok:
		return x->got;
	case Cgone:
		error(Ehungup);
	case Cstall:
		error(Estalled);
	case Cbabble:
		error("usb: the device sent too much");
	}
	error("usb: the device doesn't answer");
}

static long
ohciio(Uep *ep, uchar *s, void *buf, long n, int in, u64 ms)
{
	Ohci *c;
	Odev *d;
	Oep *x;
	uchar *p;
	long k, got, total;

	c = ep->d->hc->ctlr;
	d = ep->d->aux;
	x = ep->aux;
	if(n > Usbmaxio || (s != nil && n > Usbmaxctl))
		error(Ebadarg);
	if(x == nil)
		error(Ehungup);
	p = buf;
	total = 0;
	do{
		k = n - total;
		if(k > x->max)
			k = x->max;
		if(!in && k > 0)
			memmove(pageva(x->data), p + total, k);
		got = one(c, d, x, s, k, in, ms);
		if(in && got > 0)
			memmove(p + total, pageva(x->data), got);
		total += got;
	}while(got == k && total < n);
	return total;
}

static void
freeep(Oep *x)
{
	if(x->pg != nil)
		pagefree(x->pg);
	if(x->data != nil)
		pagefree(x->data);
	free(x);
}

static u32
edctl(Uep *ep, Odev *d)
{
	u32 v;

	v = d->addr | (ep->n/2)<<7 | (u32)ep->desc.mps<<Emps;
	if(ep->desc.type != Epctl)
		v |= ep->desc.in ? Ein : Eout;
	if(ep->d->speed == Ulow)
		v |= Elow;
	return v;
}

/* where in the tree: how often, at the least busy of the leaves it could be under */
static void
schedule(Ohci *c, Uep *ep, Oep *x)
{
	int best, i, l;

	for(l = 0; l < Nlevel-1 && 2<<l <= ep->desc.interval; l++)
		;
	x->level = l;
	best = 0;
	for(i = 1; i < 1<<l; i++)
		if(c->load[i] < c->load[best])
			best = i;
	x->leaf = best;
	for(i = best; i < Nleaf; i += 1<<l)
		c->load[i]++;
}

static Oep*
newep(Ohci *c, Uep *ep, Odev *d)
{
	uchar *p;
	Oep *x;
	int i;

	if((x = malloc(sizeof *x)) == nil)
		error(Enomem);
	x->pg = pagealloclow(0, Okernel);
	x->data = pagealloclow(0, Okernel);
	if(x->pg == nil || x->data == nil){
		freeep(x);
		error(Enomem);
	}
	p = pageva(x->pg);
	memset(p, 0, PGSIZE);
	x->ed = (Ed*)p;
	for(i = 0; i < Ntd; i++)
		x->td[i] = (Td*)(p + 32 + 16*i);
	x->type = ep->desc.type;
	x->port = ep->d->rootport;
	x->max = PGSIZE;
	if(ep->desc.mps > 0 && x->type != Epctl){
		x->max -= x->max % ep->desc.mps;
		if(x->max > Maxpkts*ep->desc.mps)
			x->max = Maxpkts*ep->desc.mps;
	}
	x->ed->ctl = edctl(ep, d);
	x->ed->tail = x->ed->head = pa32(x->td[0]);
	qlock(&c->schedl);
	if(x->type == Epintr)
		schedule(c, ep, x);
	linkin(c, x);
	qunlock(&c->schedl);
	return x;
}

static void
delep(Ohci *c, Oep *x)
{
	qlock(&c->schedl);
	unlink(c, x);
	if(x->type == Epintr)
		for(int i = x->leaf; i < Nleaf; i += 1<<x->level)
			c->load[i]--;
	qunlock(&c->schedl);
	freeep(x);
}

static int
myspeed(Udev *u)
{
	return u->speed == Ufull || u->speed == Ulow;
}

static void
ohciepopen(Uep *ep)
{
	Ohci *c;

	c = ep->d->hc->ctlr;
	if(c->dead)
		error(Ehungup);
	ep->aux = newep(c, ep, ep->d->aux);
}

static void
ohciepabort(Uep *ep)
{
	Ohci *c;
	Oep *x;

	c = ep->d->hc->ctlr;
	if((x = ep->aux) == nil)
		return;
	ilock(&c->l);
	x->closed = 1;
	iunlock(&c->l);
	stop(c, x, Cgone);
}

static void
ohciepclose(Uep *ep)
{
	if(ep->aux != nil)
		delep(ep->d->hc->ctlr, ep->aux);
	ep->aux = nil;
}

/* it's idle, as lk says */
static void
ohciepreset(Uep *ep)
{
	Ohci *c;
	Oep *x;

	c = ep->d->hc->ctlr;
	if((x = ep->aux) == nil)
		error(Ehungup);
	qlock(&c->schedl);
	x->ed->ctl |= Eskip;
	waitms(Forget);
	ilock(&c->l);
	x->ed->head = x->ed->tail;	/* no toggle, nor halt */
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	x->ed->ctl &= ~Eskip;
	iunlock(&c->l);
	qunlock(&c->schedl);
}

static void
ohcimps0(Udev *u)
{
	Oep *x;

	if((x = u->ep[1]->aux) != nil)
		x->ed->ctl = edctl(u->ep[1], u->aux);
}

static void
ohcihub(Udev *u, int nport, int ttt, int mtt)
{
	USED(u);
	USED(nport);
	USED(ttt);
	USED(mtt);
}

/* it's at address 0, alone there: whoever reset its port holds resetl */
static void
ohciopen(Udev *u)
{
	uchar s[8];
	Ohci *c;
	Odev *d;
	int a;

	c = u->hc->ctlr;
	if(c->dead)
		error(Ehungup);
	if(!myspeed(u))
		error("usb: not a speed of its controller's");
	if((d = malloc(sizeof *d)) == nil)
		error(Enomem);
	u->aux = d;
	qlock(&c->addrl);
	for(a = 1; a <= Maxaddr && c->addr[a]; a++)
		;
	if(a <= Maxaddr)
		c->addr[a] = 1;
	qunlock(&c->addrl);
	if(waserror()){
		if(u->ep[1]->aux != nil)
			delep(c, u->ep[1]->aux);
		u->ep[1]->aux = nil;
		if(a <= Maxaddr)
			c->addr[a] = 0;
		u->aux = nil;
		free(d);
		nexterror();
	}
	if(a > Maxaddr)
		error("too many devices");
	u->ep[1]->aux = newep(c, u->ep[1], d);
	usbsetup(s, Rh2d|Rstd|Rdev, Rsetaddr, a, 0, 0);
	ohciio(u->ep[1], s, nil, 0, 0, Ctlms);
	waitms(Setaddrms);
	d->addr = a;
	ohcimps0(u);
	poperror();
}

static void
ohciclose(Udev *u)
{
	Ohci *c;
	Odev *d;
	Uep *ep;
	int i;

	c = u->hc->ctlr;
	d = u->aux;
	ilock(&c->l);
	d->gone = 1;
	iunlock(&c->l);
	for(i = 1; i < Nuep; i++)
		if((ep = u->ep[i]) != nil && ep->aux != nil)
			stop(c, ep->aux, Cgone);
}

static void
ohcirelease(Udev *u)
{
	Ohci *c;
	Odev *d;

	c = u->hc->ctlr;
	d = u->aux;
	u->aux = nil;
	c->addr[d->addr] = 0;
	free(d);
}

/* writing a port's register does what its ones say, and leaves the rest */
static void
portdo(Ohci *c, int p, u32 bits)
{
	w32(c, Rhport + 4*(p-1), bits);
}

/* port p reset, for long enough: its device's speed, or -1 */
static int
enable(Ohci *c, int p)
{
	int ms, all;

	for(all = 0; all < Resetms; all += Recoverms){
		portdo(c, p, Prs);
		for(ms = 0; (portstatus(c, p) & Prsc) == 0; ms++){
			if(ms >= Onems || (portstatus(c, p) & Ccs) == 0)
				return -1;
			waitms(1);
		}
		portdo(c, p, Prsc);
		if((portstatus(c, p) & Ccs) == 0)
			return -1;
	}
	waitms(Recoverms);
	portdo(c, p, Changes);
	if((portstatus(c, p) & (Ccs|Pes)) != (Ccs|Pes))
		return -1;
	return portstatus(c, p) & Lsda ? Ulow : Ufull;
}

static void
plugged(Ohci *c, int p)
{
	int i, n, speed;

	for(i = n = 0; i < Settlems && n < Bouncems; i += Pollms, n += Pollms){
		waitms(Pollms);
		if(portstatus(c, p) & Csc){
			portdo(c, p, Csc);
			i = -Pollms;
		}
		if((portstatus(c, p) & Ccs) == 0)
			return;
	}
	for(i = 0; i < Attempts && (portstatus(c, p) & Ccs); i++){
		qlock(&c->hci.resetl);
		if(waserror()){
			portdo(c, p, Ccs);		/* written: off, so that it doesn't answer at an address another may be given */
			qunlock(&c->hci.resetl);
			print("torch: %s: port %d: %s\n", c->hci.name, p, up->errstr);
			continue;
		}
		speed = enable(c, p);
		w32(c, Intstatus, Rhsc);
		w32(c, Intenable, Rhsc);	/* so that its being unplugged meanwhile is heard of */
		if(speed >= 0)
			c->dev[p] = usbattach(&c->hci, nil, p, speed);
		poperror();
		qunlock(&c->hci.resetl);
		if(speed >= 0)
			return;
	}
	if(portstatus(c, p) & Ccs)
		c->bad[p] = 1;
}

static void
port(Ohci *c, int p)
{
	u32 v;

	v = portstatus(c, p);
	if(v & Changes)
		portdo(c, p, v & Changes);
	if((v & (Csc|Ccs)) != Ccs || (v & Pesc))
		c->bad[p] = 0;
	if(c->dev[p] != nil && ((v & (Csc|Ccs)) != Ccs || (v & Pes) == 0)){
		usbdetach(c->dev[p]);
		usbput(c->dev[p]);
		c->dev[p] = nil;
	}
	if((v & Ccs) && c->dev[p] == nil && !c->bad[p])
		plugged(c, p);
}

static int
portevent(void *a)
{
	return ((Ohci*)a)->portevent;
}

static void
ohciproc(void *a)
{
	Ohci *c;
	int p;

	c = a;
	for(;;){
		c->portevent = 0;
		if(c->dead == 1){
			print("torch: %s: it has failed\n", c->hci.name);
			c->dead = 2;
		}
		for(p = 1; p <= c->hci.nport; p++){
			if(!c->dead)
				port(c, p);
			else if(c->dev[p] != nil){
				usbdetach(c->dev[p]);
				usbput(c->dev[p]);
				c->dev[p] = nil;
			}
		}
		if(!c->dead){
			w32(c, Intstatus, Rhsc);
			w32(c, Intenable, Rhsc);
		}
		tsleepkeep(&c->portr, portevent, c, Idlems);
	}
}

static void
spin(u64 ns)
{
	u64 t;

	for(t = archns(); archns() - t < ns; )
		archpause();
}

/*
 * The controller taken from the firmware (5.1.1.3.3), reset and started: spun for, since this is at
 * boot. The frame's length is the firmware's to have tuned, and is kept.
 */
static char*
begin(Ohci *c)
{
	u32 fm, len;
	u64 t;

	if(r32(c, Control) & Ir){
		w32(c, Intenable, 1<<30);	/* a change of owner is told by an SMI */
		w32(c, Cmdstatus, Ocr);
		for(t = archns(); r32(c, Control) & Ir; archpause())
			if(archns() - t > (u64)Handoffms*1000000){
				print("torch: ohci: the firmware won't let go of it\n");
				break;
			}
	}
	w32(c, Intdisable, ~0U);
	fm = r32(c, Fminterval);
	len = fm & 0x3fff;
	if(len < Bitframe - 200 || len > Bitframe + 200)
		len = Bitframe;
	w32(c, Control, 0);			/* the bus reset, and everything off */
	r32(c, Control);
	spin((u64)Busresetms*1000000);
	w32(c, Cmdstatus, Hcr);
	for(t = archns(); r32(c, Cmdstatus) & Hcr; archpause())
		if(archns() - t > (u64)Startms*1000000)
			return "it won't reset";
	/* suspended now, and to be started within 2 ms (5.1.1.4) */
	w32(c, Hcca, pagepa(c->pg));
	w32(c, Ctlhead, pa32(c->ctl.ed));
	w32(c, Bulkhead, pa32(c->bulk.ed));
	w32(c, Ctlcur, 0);
	w32(c, Bulkcur, 0);
	w32(c, Fminterval, (~fm & 1U<<31) | (len - 210)*6/7<<16 | len);	/* the largest packet (5.4) */
	w32(c, Periodicstart, len*9/10);
	w32(c, Control, Cbsr|Ple|Cle|Ble|Operational);
	w32(c, Intstatus, ~0U);
	w32(c, Rhstatus, Lpsc);
	for(int i = 1; i <= c->hci.nport; i++)
		portdo(c, i, Pps);
	if((r32(c, Control) & Hcfs) != Operational)
		return "it won't start";
	return nil;
}

/* an ED that does nothing, at p */
static void
headed(Oep *h, uchar *p, u32 next)
{
	h->ed = (Ed*)p;
	h->ed->ctl = Eskip;
	h->ed->next = next;
}

static char*
lists(Ohci *c)
{
	uchar *p;
	u32 next, *table;
	int i, l, n;

	c->pg = pagealloclow(0, Okernel);
	if(c->pg == nil)
		return "no memory for its lists";
	p = pageva(c->pg);
	memset(p, 0, PGSIZE);
	table = (u32*)p;		/* the HCCA, 256 bytes, begins with the 32 leaves (4.4) */
	p += 256;
	for(l = 0; l < Nlevel; l++)
		for(i = 0; i < 1<<l; i++){
			n = (1<<l) - 1 + i;
			next = l == 0 ? 0 : pa32(c->tree[(1<<(l-1)) - 1 + (i & ((1<<(l-1)) - 1))].ed);
			headed(&c->tree[n], p, next);
			p += sizeof(Ed);
		}
	for(i = 0; i < Nleaf; i++)
		table[i] = pa32(c->tree[Nleaf - 1 + i].ed);
	headed(&c->ctl, p, 0);
	headed(&c->bulk, p + sizeof(Ed), 0);
	return nil;
}

static void
giveup(Ohci *c, char *why)
{
	print("torch: ohci %d.%d.%d: %s\n", c->pci->bdf >> 8, (c->pci->bdf >> 3) & 31, c->pci->bdf & 7, why);
	w32(c, Control, 0);
	pcimaster(c->pci, 0);
	if(c->pg != nil)
		pagefree(c->pg);
	vunmap((void*)c->r, Regsize);
	free(c);
}

void
ohciprobe(Pcidev *p)
{
	static int nohci;
	char *why;
	Ohci *c;

	if(p->ccrb != 0x0c || p->ccru != 0x03 || p->ccrp != 0x10)
		return;
	if(p->mem[0].io || p->mem[0].bar == 0 || p->mem[0].size < 0x100)
		return;
	if((c = malloc(sizeof *c)) == nil)
		return;
	c->pci = p;
	pcienable(p);
	c->r = vmap(p->mem[0].bar, Regsize);
	if(c->r == nil){
		free(c);
		return;
	}
	c->hci.nport = r32(c, Rhdesca) & Nports;
	if(c->hci.nport == 0 || c->hci.nport > Maxport){
		giveup(c, "its registers make no sense");
		return;
	}
	if((why = lists(c)) != nil){
		giveup(c, why);
		return;
	}
	pcimaster(p, 1);
	if((why = begin(c)) != nil){
		giveup(c, why);
		return;
	}
	snprint(c->hci.name, sizeof c->hci.name, "ohci%d", nohci);
	c->hci.ctlr = c;
	c->hci.open = ohciopen;
	c->hci.close = ohciclose;
	c->hci.release = ohcirelease;
	c->hci.mps0 = ohcimps0;
	c->hci.hub = ohcihub;
	c->hci.epopen = ohciepopen;
	c->hci.epabort = ohciepabort;
	c->hci.epclose = ohciepclose;
	c->hci.epreset = ohciepreset;
	c->hci.io = ohciio;
	if(kproc(c->hci.name, ohciproc, c) == nil){
		giveup(c, "no memory for its process");
		return;
	}
	nohci++;
	c->intr = pciintrenable(p, intr, c, c->hci.name) == 0 || pcilineenable(p, intr, c, c->hci.name) == 0;
	if(!c->intr){
		c->poll.f = polled;
		c->poll.arg = c;
		c->poll.when = archns() + (u64)Pollms*1000000;
		timeradd(&c->poll);
	}
	w32(c, Intenable, Mie|Wdh|Ue|Rhsc);
	p->driver = c->hci.name;
	hciadd(&c->hci);
	print("torch: %s: %d ports, %s\n", c->hci.name, c->hci.nport, c->intr ? p->intr : "polled");
}
