#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "usb.h"

/*
 * EHCI, USB 2's host controller ("Enhanced Host Controller Interface
 * Specification for Universal Serial Bus", revision 1.0; section numbers
 * are its). It drives high speed devices, and slower ones behind a high
 * speed hub, whose transaction translator (TT) does it for them. A slower
 * one in a port of its own is handed to the port's companion, another
 * controller (ohci.c), which hands the port back when it's unplugged.
 *
 * The controller is given work in memory. Each endpoint has a queue head
 * (QH), on one of two lists: the asynchronous one, a ring it goes round and
 * round, or the periodic one, a tree it goes down in each millisecond, from
 * one of 32 leaves, so that an endpoint is come to every 1, 2, 4... 32 of
 * them. From a QH hang transfer descriptors (qTDs), of which the one being
 * done is copied into the QH, its overlay, and back.
 *
 * One transfer is under way on an endpoint at a time (usb.c sees to it), so
 * a QH that isn't busy isn't being written by the controller, and may be.
 * One that is busy is taken off its list, and the controller waited for to
 * have forgotten it, before it's touched.
 *
 * What the controller reads and writes is in memory below 4 GB, since it
 * may not be able to reach any other: a transfer's data is copied to and
 * from a buffer there.
 *
 * c->l guards the QHs and what's become of them; c->schedl the lists, and
 * taking things off them.
 */

enum {
	/* capability registers (2.2) */
	Caplength = 0x00,	/* 8 bits */
	Hcsparams = 0x04,
	Hccparams = 0x08,

	/* Hccparams */
	Ac64	= 1<<0,

	/* operational registers (2.3) */
	Usbcmd	= 0x00,
	Usbsts	= 0x04,
	Usbintr	= 0x08,
	Ctrldsseg = 0x10,	/* the top half of where all it uses in memory is */
	Periodic = 0x14,	/* the frame list */
	Async	= 0x18,		/* a QH of the asynchronous list */
	Configflag = 0x40,	/* the ports are this controller's, not its companions' */
	Portsc	= 0x44,

	/* Usbcmd */
	Run	= 1<<0,
	Hcreset	= 1<<1,
	Pse	= 1<<4,		/* the periodic list is on */
	Ase	= 1<<5,		/* and the asynchronous one */
	Iaad	= 1<<6,		/* say when nothing taken off the asynchronous list is remembered */
	Itc1	= 1<<16,	/* an interrupt at most every microframe */

	/* Usbsts */
	Usbint	= 1<<0,
	Errint	= 1<<1,
	Pcd	= 1<<2,		/* a port has changed */
	Hse	= 1<<4,		/* the machine's memory gave it an error */
	Iaa	= 1<<5,		/* nothing is */
	Halted	= 1<<12,

	/* Portsc */
	Ccs	= 1<<0,
	Csc	= 1<<1,
	Ped	= 1<<2,
	Pec	= 1<<3,
	Occ	= 1<<5,
	Pr	= 1<<8,
	Kstate	= 1<<10,	/* the lines, before a reset: a low speed device's */
	Lines	= 3<<10,
	Pp	= 1<<12,
	Owner	= 1<<13,	/* the companion's */
	Changes	= Csc|Pec|Occ,

	/* the extended capability, in PCI's configuration space (2.1.7) */
	Caplegacy = 1,
	Biosowns = 1<<16,
	Osowns	= 1<<24,

	/* a link, in a list */
	Term	= 1<<0,
	Tqh	= 1<<1,

	/* a QH's characteristics (3.6.2) */
	Cspeed	= 12,		/* 0 full, 1 low, 2 high */
	Cdtc	= 1<<14,	/* toggles come from the qTDs */
	Chead	= 1<<15,	/* of the reclamation list: the asynchronous one's, always there */
	Cmps	= 16,
	Cctl	= 1<<27,	/* a control endpoint, not high speed */

	/* a qTD's token, and an overlay's (3.5.3) */
	Sactive	= 1<<7,
	Shalted	= 1<<6,
	Sbuf	= 1<<5,
	Sbabble	= 1<<4,
	Sxact	= 1<<3,
	Smissed	= 1<<2,
	Pout	= 0<<8,
	Pin	= 1<<8,
	Psetup	= 2<<8,
	Tries	= 3<<10,
	Ioc	= 1<<15,
	Tbytes	= 16,
	Toggle	= 1<<31,

	/* how a transfer ended */
	Cok	= 0,
	Cstall,
	Cbabble,
	Cerror,
	Cgone,

	Nlevel	= 6,		/* of the periodic tree: 1<<n milliseconds */
	Nleaf	= 32,
	Nframe	= 1024,
	Qsize	= 128,		/* a QH's room, or a qTD's: a 64 bit controller's are longer */
	Nqtd	= 3,
	Bulkorder = 2,		/* a bulk endpoint's buffer, 16 KB: a qTD does five pages at most */
	Maxport	= 15,

	Maxaddr	= 127,
	Setaddrms = 10,		/* a device's given that long to take its address up (USB 2.0, 9.2.6.3) */
	Startms	= 250,
	Handoffms = 1000,
	Settlems = 100,		/* a new device's power (USB 2.0, 7.1.7.3) */
	Bouncems = 1000,
	Resetms	= 50,		/* a root port's (7.1.7.5) */
	Endms	= 5,		/* and after it's told to end (2.3.9) */
	Recoverms = 10,
	Doorms	= 100,
	Frameforget = 3,	/* ms: the controller reads ahead a microframe or so of the periodic list */
	Pollms	= 10,
	Idlems	= 1000,
	Attempts = 3,
};

typedef struct Qtd Qtd;
struct Qtd {
	volatile u32	next;
	volatile u32	alt;
	volatile u32	token;
	volatile u32	buf[5];
	volatile u32	bufhi[5];
};

typedef struct Qh Qh;
struct Qh {
	volatile u32	link;
	volatile u32	chars;
	volatile u32	caps;
	volatile u32	cur;
	Qtd	o;		/* the overlay */
};

typedef struct Eep Eep;
typedef struct Edev Edev;
typedef struct Ehci Ehci;

/* an endpoint */
struct Eep {
	Page	*pg;		/* its QH, qTDs and setup packet */
	Page	*data;
	int	order;
	Qh	*qh;
	Qtd	*td[Nqtd];
	int	max;		/* bytes at once */
	int	intr;
	int	level, leaf;	/* where it is in the tree */
	int	linked;
	Eep	*next;		/* on its list: the QHs' own order */

	/* c->l */
	Eep	*bnext;		/* busy */
	int	busy;
	int	closed;
	int	last;		/* the qTD that ends it */
	int	first;		/* the one whose bytes count */
	long	want, got;
	int	done;
	int	code;
	Rendez	rz;
};

struct Edev {
	int	addr;
	int	gone;
};

struct Ehci {
	Hci	hci;
	Pcidev	*pci;
	usize	size;
	volatile u8 *cap, *op;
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
	Page	*frames;
	Page	*heads[2];	/* the tree's QHs */
	Page	*apg;		/* the asynchronous list's */
	Eep	async;		/* the heads: only qh and next are used */
	Eep	tree[2*Nleaf - 1];
	int	load[Nleaf];

	Lock	l;
	Eep	*busy;
};

static u32
r32(volatile u8 *r, int off)
{
	return *(volatile u32*)(r + off);
}

static void
w32(volatile u8 *r, int off, u32 v)
{
	*(volatile u32*)(r + off) = v;
}

static u32
pa32(void *v)
{
	return PADDR(v);
}

static u32
qhlink(Eep *x)
{
	return pa32(x->qh) | Tqh;
}

/* a transfer has ended. c->l held */
static void
finish(Ehci *c, Eep *x, int code)
{
	Eep **l;

	for(l = &c->busy; *l != nil && *l != x; l = &(*l)->bnext)
		;
	if(*l != nil)
		*l = x->bnext;
	x->busy = 0;
	x->code = code;
	x->done = 1;
	wakeup(&x->rz);
}

/* has it? c->l held */
static void
look(Ehci *c, Eep *x)
{
	u32 t;
	int i;

	for(i = 0; i <= x->last; i++){
		t = x->td[i]->token;
		if(t & Sactive){
			/* a short data stage goes on to the status stage, but the rest are in order */
			return;
		}
		if(i == x->first)
			x->got = x->want - (t>>Tbytes & 0x7fff);
		if(t & Shalted){
			finish(c, x, t & Sbabble ? Cbabble : (t & Tries) != 0 && (t & (Sbuf|Sxact|Smissed)) == 0 ? Cstall : Cerror);
			return;
		}
	}
	finish(c, x, Cok);
}

static void
lookall(Ehci *c)
{
	Eep *x, *next;

	ilock(&c->l);
	for(x = c->busy; x != nil; x = next){
		next = x->bnext;
		look(c, x);
	}
	iunlock(&c->l);
}

/* beyond use: nothing more is asked of it, and it's kept from memory, which is about to be given back */
static void
failed(Ehci *c)
{
	w32(c->op, Usbcmd, 0);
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
service(Ehci *c)
{
	u32 s;

	s = r32(c->op, Usbsts);
	if(s == ~0U){
		failed(c);
		return;
	}
	s &= Usbint|Errint|Pcd|Hse;
	if(s == 0)
		return;
	w32(c->op, Usbsts, s);
	if(s & Hse){
		failed(c);
		return;
	}
	if(s & (Usbint|Errint))
		lookall(c);
	if(s & Pcd){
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
	Ehci *c;

	c = a;
	service(c);
	c->poll.when = archns() + (u64)Pollms*1000000;
	timeradd(&c->poll);
}

/* schedl held: on its list, at the front of it, after the head */
static void
linkin(Ehci *c, Eep *x)
{
	Eep *h;

	h = x->intr ? &c->tree[(1<<x->level) - 1 + x->leaf] : &c->async;
	x->next = h->next;
	x->qh->link = h->qh->link;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	h->qh->link = qhlink(x);
	h->next = x;
	x->linked = 1;
}

/* schedl held: off it, and forgotten */
static void
unlink(Ehci *c, Eep *x)
{
	Eep *h;
	int ms;

	if(!x->linked)
		return;
	x->linked = 0;
	for(h = x->intr ? &c->tree[(1<<x->level) - 1 + x->leaf] : &c->async; h->next != nil && h->next != x; h = h->next)
		;
	if(h->next == nil)
		return;
	h->next = x->next;
	h->qh->link = x->qh->link;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if(c->dead)
		return;
	if(x->intr){
		waitms(Frameforget);
		return;
	}
	/* 4.8.2 */
	w32(c->op, Usbsts, Iaa);
	w32(c->op, Usbcmd, r32(c->op, Usbcmd) | Iaad);
	for(ms = 0; (r32(c->op, Usbsts) & Iaa) == 0; ms++){
		if(ms >= Doorms || c->dead){
			print("torch: %s: it doesn't answer\n", c->hci.name);
			failed(c);
			return;
		}
		waitms(1);
	}
	w32(c->op, Usbsts, Iaa);
}

/*
 * The transfer under way on it stopped, if it hasn't ended by itself
 * meanwhile, and the QH ready for another; if code isn't Cok, whoever waits
 * for it hears.
 */
static void
stop(Ehci *c, Eep *x, int code)
{
	qlock(&c->schedl);
	if(x->busy){
		unlink(c, x);
		ilock(&c->l);
		if(x->busy)
			look(c, x);
		if(x->busy){
			finish(c, x, code);
			if(code == Cok)
				x->done = 0;
		}
		x->qh->o.next = Term;
		x->qh->o.alt = Term;
		x->qh->o.token &= Toggle;
		iunlock(&c->l);
		linkin(c, x);
	}
	qunlock(&c->schedl);
}

static void
fill(Qtd *t, u32 token, u32 pa, long n, Qtd *next)
{
	int i;

	t->next = next != nil ? pa32(next) : Term;
	t->alt = Term;
	for(i = 0; i < 5; i++){
		t->buf[i] = i == 0 ? pa : (pa & ~0xfffU) + i*4096;
		t->bufhi[i] = 0;
	}
	if(n == 0)
		t->buf[0] = 0;
	t->token = token | Tries | Sactive | (u32)n<<Tbytes;
}

/* put on its QH, and begun. c->l held */
static void
start(Ehci *c, Eep *x, uchar *s, long n, int in)
{
	uchar *sp;
	u32 data;
	Qh *q;

	q = x->qh;
	data = pagepa(x->data);
	x->want = n;
	x->got = 0;
	x->done = 0;
	x->first = 0;
	if(s == nil){
		fill(x->td[0], (in ? Pin : Pout) | Ioc, data, n, nil);
		x->last = 0;
	}else{
		sp = (uchar*)q + (1 + Nqtd)*Qsize;
		memmove(sp, s, 8);
		fill(x->td[2], (n > 0 && in ? Pout : Pin) | Toggle | Ioc, 0, 0, nil);
		if(n > 0){
			fill(x->td[1], (in ? Pin : Pout) | Toggle, data, n, x->td[2]);
			x->td[1]->alt = pa32(x->td[2]);
			x->first = 1;
		}
		fill(x->td[0], Psetup, pa32(sp), 8, n > 0 ? x->td[1] : x->td[2]);
		x->last = 2;
		if(n == 0)
			x->td[1]->token = 0;
	}
	x->busy = 1;
	x->bnext = c->busy;
	c->busy = x;
	/* 4.10.2: it goes on to next, seeing the overlay neither active nor halted, with nothing left to move. If it was halted, it has a next already */
	q->o.next = Term;
	q->o.alt = Term;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	q->o.token &= Toggle;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	q->o.next = pa32(x->td[0]);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static int
xdone(void *a)
{
	return ((Eep*)a)->done;
}

/* as much of a transfer as goes at once */
static long
one(Ehci *c, Edev *d, Eep *x, uchar *s, long n, int in, u64 ms)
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
				error(Etimedout);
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
ehciio(Uep *ep, uchar *s, void *buf, long n, int in, u64 ms)
{
	Ehci *c;
	Edev *d;
	Eep *x;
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
freeep(Eep *x)
{
	if(x->pg != nil)
		pagefree(x->pg);
	if(x->data != nil)
		pagefree(x->data);
	free(x);
}

static u32
chars(Uep *ep, Edev *d)
{
	u32 v;
	int speed;

	speed = ep->d->speed;
	v = d->addr | (ep->n/2)<<8 | (speed == Uhigh ? 2 : speed == Ulow ? 1 : 0)<<Cspeed | (u32)ep->desc.mps<<Cmps;
	if(ep->desc.type == Epctl){
		v |= Cdtc;
		if(speed != Uhigh)
			v |= Cctl;
	}
	return v;
}

/* how often, and in which microframes: of high speed, or through a TT, begun in the first, and its answer looked for in the third to fifth (4.12.2) */
static u32
schedule(Ehci *c, Uep *ep, Eep *x)
{
	int iv, best, i, j, l, load;

	iv = ep->desc.interval;
	if(iv < 1)
		iv = 1;
	if(ep->d->speed == Uhigh){
		if(iv > 16)
			iv = 16;
		l = iv - 4;		/* 1<<(iv-1) microframes */
	}else
		for(l = 0; l < Nlevel-1 && 2<<l <= iv; l++)
			;
	x->level = l < 0 ? 0 : l > Nlevel-1 ? Nlevel-1 : l;
	/* the least busy of the leaves it could be under */
	best = 0;
	for(i = 1; i < 1<<x->level; i++){
		load = c->load[i] - c->load[best];
		if(load < 0)
			best = i;
	}
	x->leaf = best;
	for(j = best; j < Nleaf; j += 1<<x->level)
		c->load[j]++;
	if(ep->d->speed != Uhigh)
		return 0x01 | 0x1c<<8;
	return l == -3 ? 0xff : l == -2 ? 0x55 : l == -1 ? 0x11 : 0x01;
}

static void
unschedule(Ehci *c, Eep *x)
{
	if(x->intr)
		for(int j = x->leaf; j < Nleaf; j += 1<<x->level)
			c->load[j]--;
}

static Eep*
newep(Ehci *c, Uep *ep, Edev *d)
{
	uchar *p;
	Udev *u;
	Eep *x;
	u32 caps;
	int i;

	u = ep->d;
	if((x = malloc(sizeof *x)) == nil)
		error(Enomem);
	x->order = ep->desc.type == Epbulk ? Bulkorder : 0;
	x->pg = pagealloclow(0, Okernel);
	x->data = pagealloclow(x->order, Okernel);
	if(x->pg == nil || x->data == nil){
		freeep(x);
		error(Enomem);
	}
	p = pageva(x->pg);
	memset(p, 0, PGSIZE);
	x->qh = (Qh*)p;
	for(i = 0; i < Nqtd; i++)
		x->td[i] = (Qtd*)(p + (1 + i)*Qsize);
	x->max = PGSIZE<<x->order;
	if(ep->desc.mps > 0 && ep->desc.type != Epctl)
		x->max -= x->max % ep->desc.mps;	/* so that each piece but the last is whole packets */
	x->intr = ep->desc.type == Epintr;
	x->qh->chars = chars(ep, d);
	caps = 1U<<30;
	if(u->speed == Uhigh && x->intr)
		caps = (u32)(ep->desc.mult < 3 ? ep->desc.mult + 1 : 1)<<30;
	if(u->speed != Uhigh && u->tthub != nil && u->tthub->aux != nil)
		caps |= ((Edev*)u->tthub->aux)->addr<<16 | (u32)u->ttport<<23;
	x->qh->o.next = Term;
	x->qh->o.alt = Term;
	qlock(&c->schedl);
	if(x->intr)
		caps |= schedule(c, ep, x);
	x->qh->caps = caps;
	linkin(c, x);
	qunlock(&c->schedl);
	return x;
}

static void
delep(Ehci *c, Eep *x)
{
	qlock(&c->schedl);
	unlink(c, x);
	unschedule(c, x);
	qunlock(&c->schedl);
	freeep(x);
}

static void
ehciepopen(Uep *ep)
{
	Ehci *c;

	c = ep->d->hc->ctlr;
	if(c->dead)
		error(Ehungup);
	if(ep->d->speed != Uhigh && ep->d->tthub == nil)
		error("usb: not a speed of its controller's");
	ep->aux = newep(c, ep, ep->d->aux);
}

static void
ehciepabort(Uep *ep)
{
	Ehci *c;
	Eep *x;

	c = ep->d->hc->ctlr;
	if((x = ep->aux) == nil)
		return;
	ilock(&c->l);
	x->closed = 1;
	iunlock(&c->l);
	stop(c, x, Cgone);
}

static void
ehciepclose(Uep *ep)
{
	if(ep->aux != nil)
		delep(ep->d->hc->ctlr, ep->aux);
	ep->aux = nil;
}

/* it's idle, as lk says: the overlay is nobody else's */
static void
ehciepreset(Uep *ep)
{
	Ehci *c;
	Eep *x;

	c = ep->d->hc->ctlr;
	if((x = ep->aux) == nil)
		error(Ehungup);
	ilock(&c->l);
	x->qh->o.token &= ~Toggle;
	iunlock(&c->l);
}

static void
ehcimps0(Udev *u)
{
	Eep *x;

	if((x = u->ep[1]->aux) != nil)
		x->qh->chars = chars(u->ep[1], u->aux);
}

static void
ehcihub(Udev *u, int nport, int ttt, int mtt)
{
	USED(u);
	USED(nport);
	USED(ttt);
	USED(mtt);
}

/* it's at address 0, alone there: whoever reset its port holds resetl */
static void
ehciopen(Udev *u)
{
	uchar s[8];
	Ehci *c;
	Edev *d;
	int a;

	c = u->hc->ctlr;
	if(c->dead)
		error(Ehungup);
	if(u->speed != Uhigh && u->tthub == nil)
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
	ehciio(u->ep[1], s, nil, 0, 0, Ctlms);
	waitms(Setaddrms);
	d->addr = a;
	ehcimps0(u);
	poperror();
}

static void
ehciclose(Udev *u)
{
	Ehci *c;
	Edev *d;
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
ehcirelease(Udev *u)
{
	Ehci *c;
	Edev *d;

	c = u->hc->ctlr;
	d = u->aux;
	u->aux = nil;
	c->addr[d->addr] = 0;
	free(d);
}

static u32
portsc(Ehci *c, int p)
{
	return r32(c->op, Portsc + 4*(p-1));
}

/* these bits set, the changes among them cleared, and those cleared */
static void
portset(Ehci *c, int p, u32 set, u32 clear)
{
	w32(c->op, Portsc + 4*(p-1), (portsc(c, p) & ~(Changes|clear)) | set);
}

/* port p reset (4.2.2): 1 a high speed device's, 0 the companion's, -1 nobody's */
static int
enable(Ehci *c, int p)
{
	int ms;

	if((portsc(c, p) & Lines) == Kstate){
		portset(c, p, Owner, 0);	/* a low speed device */
		return 0;
	}
	portset(c, p, Pr, Ped);
	waitms(Resetms);
	portset(c, p, 0, Pr);
	for(ms = 0; portsc(c, p) & Pr; ms++){
		if(ms >= Endms)
			return -1;
		waitms(1);
	}
	waitms(Recoverms);
	portset(c, p, Changes, 0);
	if((portsc(c, p) & Ccs) == 0)
		return -1;
	if(portsc(c, p) & Ped)
		return 1;
	portset(c, p, Owner, 0);		/* a full speed one */
	return 0;
}

static void
plugged(Ehci *c, int p)
{
	int i, n, r;

	for(i = n = 0; i < Settlems && n < Bouncems; i += Pollms, n += Pollms){
		waitms(Pollms);
		if(portsc(c, p) & Csc){
			portset(c, p, Csc, 0);
			i = -Pollms;
		}
		if((portsc(c, p) & Ccs) == 0)
			return;
	}
	for(i = 0; i < Attempts && (portsc(c, p) & (Ccs|Owner)) == Ccs; i++){
		qlock(&c->hci.resetl);
		if(waserror()){
			portset(c, p, 0, Ped);		/* it isn't to answer at an address another may be given */
			qunlock(&c->hci.resetl);
			print("torch: %s: port %d: %s\n", c->hci.name, p, up->errstr);
			continue;
		}
		r = enable(c, p);
		if(r > 0)
			c->dev[p] = usbattach(&c->hci, nil, p, Uhigh);
		poperror();
		qunlock(&c->hci.resetl);
		if(r >= 0)
			return;
	}
	if((portsc(c, p) & (Ccs|Owner)) == Ccs)
		c->bad[p] = 1;
}

static void
port(Ehci *c, int p)
{
	u32 v;

	v = portsc(c, p);
	if(v & Changes)
		portset(c, p, v & Changes, 0);
	if((v & (Csc|Ccs)) != Ccs || (v & Pec))
		c->bad[p] = 0;
	if(c->dev[p] != nil && ((v & (Csc|Ccs)) != Ccs || (v & Ped) == 0)){
		usbdetach(c->dev[p]);
		usbput(c->dev[p]);
		c->dev[p] = nil;
	}
	if((v & (Ccs|Owner)) == Ccs && c->dev[p] == nil && !c->bad[p])
		plugged(c, p);
}

static int
portevent(void *a)
{
	return ((Ehci*)a)->portevent;
}

static void
ehciproc(void *a)
{
	Ehci *c;
	u32 sts;
	int p;

	c = a;
	for(;;){
		c->portevent = 0;
		sts = r32(c->op, Usbsts);
		if(!c->dead && (sts == ~0U || (sts & (Hse|Halted))))
			failed(c);
		if(c->dead == 1){
			print("torch: %s: it has failed: status %x\n", c->hci.name, sts);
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
		tsleepkeep(&c->portr, portevent, c, Idlems);
	}
}

/* for bits of r to be what they're to be: spun for, since this is at boot */
static int
until(volatile u8 *r, int off, u32 bits, u32 want)
{
	u64 t;

	for(t = archns(); (r32(r, off) & bits) != want; archpause())
		if(archns() - t > (u64)Startms*1000000)
			return -1;
	return 0;
}

/* the controller taken from the firmware, whose way of doing without us is its SMIs (2.1.7, 5.1) */
static void
handoff(Pcidev *p, u32 cc)
{
	u64 t;
	u32 v;
	int off, n;

	off = cc>>8 & 0xff;
	for(n = 0; off >= 0x40 && n < 16; n++){
		v = pcicfgr(p->bdf, off, 4);
		if((v & 0xff) == Caplegacy){
			if(v & Biosowns){
				pcicfgw(p->bdf, off, 4, v | Osowns);
				for(t = archns(); pcicfgr(p->bdf, off, 4) & Biosowns; archpause())
					if(archns() - t > (u64)Handoffms*1000000){
						print("torch: ehci: the firmware won't let go of it\n");
						pcicfgw(p->bdf, off + 2, 1, 0);
						break;
					}
			}
			pcicfgw(p->bdf, off + 4, 4, 0);		/* its SMIs, off */
		}
		off = v>>8 & 0xff;
	}
}

static char*
reset(Ehci *c)
{
	w32(c->op, Usbintr, 0);
	w32(c->op, Usbcmd, r32(c->op, Usbcmd) & ~(Run|Pse|Ase));
	if(until(c->op, Usbsts, Halted, Halted) < 0)
		return "it won't stop";
	w32(c->op, Usbcmd, Hcreset);
	if(until(c->op, Usbcmd, Hcreset, 0) < 0)
		return "it won't reset";
	return nil;
}

/* a QH that does nothing, at p */
static void
headqh(Eep *h, uchar *p, u32 link, u32 ch, u32 caps)
{
	h->qh = (Qh*)p;
	h->qh->link = link;
	h->qh->chars = ch;
	h->qh->caps = caps;
	h->qh->o.next = Term;
	h->qh->o.alt = Term;
	h->qh->o.token = Shalted;
}

/* the lists: the tree with a head at every place in it, so that there's always one, as AMD's controllers want (docs/hw/laptop.md) */
static char*
lists(Ehci *c)
{
	uchar *p;
	u32 *f, link;
	int i, l, n, perpage;

	c->frames = pagealloclow(0, Okernel);
	c->heads[0] = pagealloclow(0, Okernel);
	c->heads[1] = pagealloclow(0, Okernel);
	c->apg = pagealloclow(0, Okernel);
	if(c->frames == nil || c->heads[0] == nil || c->heads[1] == nil || c->apg == nil)
		return "no memory for its lists";
	memset(pageva(c->heads[0]), 0, PGSIZE);
	memset(pageva(c->heads[1]), 0, PGSIZE);
	memset(pageva(c->apg), 0, PGSIZE);
	perpage = PGSIZE / Qsize;
	for(l = 0; l < Nlevel; l++)
		for(i = 0; i < 1<<l; i++){
			n = (1<<l) - 1 + i;
			p = (uchar*)pageva(c->heads[n/perpage]) + (n%perpage)*Qsize;
			link = l == 0 ? Term : qhlink(&c->tree[(1<<(l-1)) - 1 + (i & ((1<<(l-1)) - 1))]);
			headqh(&c->tree[n], p, link, 2<<Cspeed | 64<<Cmps, 1U<<30 | 1);
		}
	f = pageva(c->frames);
	for(i = 0; i < Nframe; i++)
		f[i] = qhlink(&c->tree[Nleaf - 1 + i%Nleaf]);
	headqh(&c->async, pageva(c->apg), 0, Chead | 2<<Cspeed | 64<<Cmps, 1U<<30);
	c->async.qh->link = qhlink(&c->async);
	return nil;
}

static void
giveup(Ehci *c, char *why)
{
	Page *pg[] = {c->frames, c->heads[0], c->heads[1], c->apg};

	print("torch: ehci %d.%d.%d: %s\n", c->pci->bdf >> 8, (c->pci->bdf >> 3) & 31, c->pci->bdf & 7, why);
	pcimaster(c->pci, 0);
	for(int i = 0; i < (int)nelem(pg); i++)
		if(pg[i] != nil)
			pagefree(pg[i]);
	vunmap((void*)c->cap, c->size);
	free(c);
}

void
ehciprobe(Pcidev *p)
{
	static int nehci;
	u32 sp, cc, caplen;
	char *why;
	Ehci *c;

	if(p->ccrb != 0x0c || p->ccru != 0x03 || p->ccrp != 0x20)
		return;
	if(p->mem[0].io || p->mem[0].bar == 0 || p->mem[0].size < 0x100)
		return;
	if((c = malloc(sizeof *c)) == nil)
		return;
	c->pci = p;
	c->size = 0x100;
	pcienable(p);
	c->cap = vmap(p->mem[0].bar, c->size);
	if(c->cap == nil){
		free(c);
		return;
	}
	caplen = r32(c->cap, Caplength) & 0xff;
	sp = r32(c->cap, Hcsparams);
	cc = r32(c->cap, Hccparams);
	c->hci.nport = sp & 15;
	if(c->hci.nport == 0 || (caplen & 3) || caplen + Portsc + 4*c->hci.nport > c->size){
		giveup(c, "its registers make no sense");
		return;
	}
	c->op = c->cap + caplen;
	handoff(p, cc);
	if((why = reset(c)) != nil || (why = lists(c)) != nil){
		giveup(c, why);
		return;
	}
	if(cc & Ac64)
		w32(c->op, Ctrldsseg, 0);
	w32(c->op, Periodic, pagepa(c->frames));
	w32(c->op, Async, pa32(c->async.qh));
	pcimaster(p, 1);
	w32(c->op, Usbcmd, Run|Pse|Ase|Itc1);
	if(until(c->op, Usbsts, Halted, 0) < 0){
		giveup(c, "it won't start");
		return;
	}
	w32(c->op, Configflag, 1);
	for(int i = 1; i <= c->hci.nport; i++)
		portset(c, i, Pp, 0);
	snprint(c->hci.name, sizeof c->hci.name, "ehci%d", nehci);
	c->hci.ctlr = c;
	c->hci.open = ehciopen;
	c->hci.close = ehciclose;
	c->hci.release = ehcirelease;
	c->hci.mps0 = ehcimps0;
	c->hci.hub = ehcihub;
	c->hci.epopen = ehciepopen;
	c->hci.epabort = ehciepabort;
	c->hci.epclose = ehciepclose;
	c->hci.epreset = ehciepreset;
	c->hci.io = ehciio;
	if(kproc(c->hci.name, ehciproc, c) == nil){
		w32(c->op, Usbcmd, 0);
		until(c->op, Usbsts, Halted, Halted);
		giveup(c, "no memory for its process");
		return;
	}
	nehci++;
	c->intr = pciintrenable(p, intr, c, c->hci.name) == 0 || pcilineenable(p, intr, c, c->hci.name) == 0;
	if(!c->intr){
		c->poll.f = polled;
		c->poll.arg = c;
		c->poll.when = archns() + (u64)Pollms*1000000;
		timeradd(&c->poll);
	}
	w32(c->op, Usbintr, Usbint|Errint|Pcd|Hse);
	p->driver = c->hci.name;
	hciadd(&c->hci);
	print("torch: %s: %d ports, %s\n", c->hci.name, c->hci.nport, c->intr ? p->intr : "polled");
}
