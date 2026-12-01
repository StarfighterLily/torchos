#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "usb.h"

/*
 * xHCI, USB 3's host controller, which drives the slower speeds too
 * ("eXtensible Host Controller Interface for Universal Serial Bus",
 * revision 1.2; section numbers are its).
 *
 * The controller is given work as TRBs, four words each, on rings: one for
 * commands, and one for each endpoint of each device (a slot). It says
 * what has become of them on a ring of its own, of events. A ring's cycle
 * bit in each TRB tells which of the two it belongs to, and its last TRB
 * is a link back to its first.
 *
 * One transfer is under way on an endpoint at a time (usb.c sees to it),
 * so a ring is never full, and one that fails or is cancelled is got past
 * by pointing the controller at where the next will go.
 *
 * c->l guards the rings' being added to, the events, and what they say has
 * happened; c->cmdl the commands, one at a time. A device's slot is taken
 * from it under cmdl, so no command for it can reach the next one to have
 * the slot.
 */

enum {
	/* capability registers (5.3) */
	Caplength = 0x00,
	Hcsparams1 = 0x04,
	Hcsparams2 = 0x08,
	Hccparams1 = 0x10,
	Dboff	= 0x14,
	Rtsoff	= 0x18,
	Ac64	= 1<<0,		/* Hccparams1: 64-bit addresses */
	Csz	= 1<<2,		/* contexts of 64 bytes */

	/* operational registers (5.4) */
	Usbcmd	= 0x00,
	Usbsts	= 0x04,
	Pagesize = 0x08,
	Dnctrl	= 0x14,
	Crcr	= 0x18,
	Crca	= 1<<2,		/* stop the command under way */
	Crcrr	= 1<<3,		/* commands are being done */
	Dcbaap	= 0x30,
	Config	= 0x38,
	Portsc	= 0x400,	/* and 0x10 more for each port */
	Portstep = 0x10,

	Run	= 1<<0,		/* Usbcmd */
	Hcrst	= 1<<1,
	Inte	= 1<<2,

	Hch	= 1<<0,		/* Usbsts: halted */
	Hse	= 1<<2,		/* it couldn't reach memory */
	Eint	= 1<<3,
	Pcd	= 1<<4,
	Cnr	= 1<<11,	/* not ready */
	Hce	= 1<<12,	/* an error inside */

	/* Portsc (5.4.8) */
	Ccs	= 1<<0,		/* something's there */
	Ped	= 1<<1,		/* enabled; writing 1 disables it */
	Pr	= 1<<4,		/* reset it */
	Pp	= 1<<9,		/* power */
	Pspeed	= 10,		/* the device's speed, 4 bits */
	Csc	= 1<<17,	/* changes, each cleared by writing 1 */
	Pec	= 1<<18,
	Wrc	= 1<<19,
	Occ	= 1<<20,
	Prc	= 1<<21,
	Plc	= 1<<22,
	Cec	= 1<<23,
	Changes	= Csc|Pec|Wrc|Occ|Prc|Plc|Cec,
	Wpr	= 1<<31,	/* warm reset (USB 3's) */

	/* the first interrupter's registers, from the runtime registers (5.5.2) */
	Iman	= 0x20,
	Imod	= 0x24,
	Erstsz	= 0x28,
	Erstba	= 0x30,
	Erdp	= 0x38,
	Ip	= 1<<0,
	Ie	= 1<<1,
	Ehb	= 1<<3,		/* Erdp: an event is being dealt with */

	/* extended capabilities (7) */
	Caplegacy = 1,
	Capproto = 2,
	Biosowns = 1<<16,
	Osowns	= 1<<24,
	Smimask	= 1<<0 | 1<<4 | 7<<13,	/* the enables in USBLEGCTLSTS (7.1.2) */
	Smiclear = -(1<<29),	/* bits 29 to 31 */

	/* TRBs (6.4): the fourth word, and types (6.4.6) */
	Cycle	= 1<<0,
	Toggle	= 1<<1,		/* in a link: the cycle bit's other value from there */
	Isp	= 1<<2,		/* an event if it's cut short */
	Chain	= 1<<4,		/* the transfer goes on in the next */
	Ioc	= 1<<5,		/* an event when it's done */
	Idt	= 1<<6,		/* the data's in the TRB itself */
	Dirin	= 1<<16,	/* a data or status stage's direction */
	Trtout	= 2<<16,	/* a setup stage's: what data follows */
	Trtin	= 3<<16,
	Dropep	= 1<<9,		/* a configure command's: every endpoint dropped */

	Tnormal	= 1,
	Tsetup	= 2,
	Tdata	= 3,
	Tstatus	= 4,
	Tlink	= 6,
	Tenable	= 9,
	Tdisable = 10,
	Taddress = 11,
	Tconfigure = 12,
	Tevaluate = 13,
	Tresetep = 14,
	Tstopep	= 15,
	Tsetdeq	= 16,
	Etransfer = 32,
	Ecommand = 33,
	Eport	= 34,

	/* completion codes (6.4.5) */
	Csuccess = 1,
	Cdata	= 2,
	Cbabble	= 3,
	Ctrans	= 4,
	Ctrb	= 5,
	Cstall	= 6,
	Cbandwidth = 8,
	Ccontext = 19,		/* the endpoint's in no state for it */
	Cringstop = 24,
	Caborted = 25,
	Cshort	= 13,
	Cstopped = 26,
	Cstoplen = 27,
	Cstopshort = 28,
	Csplit	= 36,
	Cgone	= 256,		/* no code of its: the slot has been given up */
	Cdead	= 257,		/* nor this: the controller doesn't answer */

	/* contexts (6.2): words of one */
	Sctx	= 1,		/* in an input context, after its control context: the slot's */

	Ntrb	= PGSIZE/16,	/* on a ring, its link included */
	Maxtd	= Usbmaxio/PGSIZE + 2,	/* TRBs a transfer may take */
	Maxslot	= 64,
	Maxport	= 255,
	Maxscratch = 1023,

	Ephalted = 2,		/* an endpoint's state, in its context */
	Settletries = 20,
	Cmdms	= 5000,
	Bouncems = 2000,	/* and if it can't keep still for so long, as it is */
	Settlems = 100,		/* a thing plugged in is looked at when it's been there so long (USB 2.0, 7.1.7.3) */
	Resetms	= 500,
	Recoverms = 20,		/* after a reset (7.1.7.5's 10, and some) */
	Linkms	= 1000,		/* for a USB 3 link to train */
	Startms	= 1000,
	Pollms	= 10,
	Idlems	= 1000,
	Tries	= 3,
};

typedef struct Ring Ring;
struct Ring {
	Page	*page;
	volatile u32 *trb;
	int	enq;		/* where the next goes */
	u32	cycle;
};

typedef struct Xep Xep;
struct Xep {
	Ring	r;
	Rendez	rz;
	int	closed;

	/* the transfer under way */
	int	busy;
	int	first;		/* its first TRB */
	int	n;		/* how many */
	u32	len[Maxtd];	/* what each moves */
	int	ctl;		/* a control transfer: not over until its last TRB is */
	int	cut;		/* it was cut short, at got */
	long	got;
	int	done;
	int	code;
};

typedef struct Xdev Xdev;
struct Xdev {
	int	slot;
	Page	*out;		/* the controller's account of the device */
	Page	*in;		/* what it's to be made; under cmdl */
	int	gone;
	Xep	*ep[Nuep];
};

typedef struct Xhci Xhci;
struct Xhci {
	Hci	hci;
	Pcidev	*pci;
	uintptr	size;
	volatile u8 *cap, *op, *rt, *db;
	int	ctxsize;	/* words */
	int	nslot;
	int	intr;
	int	dead;

	Lock	l;
	Ring	ev;
	int	evat;
	Xdev	*slot[Maxslot+1];
	int	portevent;
	Rendez	portr;

	QLock	cmdl;
	Ring	cmd;
	Rendez	cmdr;
	int	cmddone;
	int	cmdcode;
	u64	cmdpa;		/* which it is */
	int	cmdslot;

	Page	*dcbaa;
	Page	*erst;
	Page	*scratch[Maxscratch];
	Page	*scratcharr;	/* where they are */
	int	nscratch;
	Timer	poll;

	u8	usb3[Maxport+1];
	u8	slottype[Maxport+1];
	Udev	*dev[Maxport+1];	/* what's on each port */
	u8	bad[Maxport+1];	/* something that doesn't work, left alone until it's unplugged */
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

/* the low half first (5.1) */
static void
w64(volatile u8 *r, int off, u64 v)
{
	w32(r, off, v);
	w32(r, off + 4, v>>32);
}

/* a page of zeros the controller may have, committed; nil if there's none */
static Page*
newpage(void)
{
	Page *p;

	if(commit(1) < 0)
		return nil;
	if((p = pagealloc(0, Okernel)) == nil){
		uncommit(1);
		return nil;
	}
	memset(pageva(p), 0, PGSIZE);
	return p;
}

static void
freepage(Page *p)
{
	if(p == nil)
		return;
	pagefree(p);
	uncommit(1);
}

static int
newring(Ring *r)
{
	if((r->page = newpage()) == nil)
		return -1;
	r->trb = pageva(r->page);
	r->enq = 0;
	r->cycle = Cycle;
	return 0;
}

/* where the next TRB goes, as the controller is told: with the cycle bit it will have */
static u64
ringat(Ring *r)
{
	return (pagepa(r->page) + 16*r->enq) | r->cycle;
}

/* a TRB on the ring. hold: its cycle bit left as the controller last had it, for ringgo to turn over once the rest is there */
static void
put(Ring *r, u64 ptr, u32 status, u32 ctl, int hold)
{
	volatile u32 *t;

	t = &r->trb[4*r->enq];
	t[0] = ptr;
	t[1] = ptr>>32;
	t[2] = status;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	t[3] = ctl | (hold ? r->cycle ^ Cycle : r->cycle);
	if(++r->enq == Ntrb-1){
		t = &r->trb[4*r->enq];
		t[0] = pagepa(r->page);
		t[1] = (u64)pagepa(r->page)>>32;
		t[2] = 0;
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		t[3] = Tlink<<10 | Toggle | (ctl & Chain) | r->cycle;
		r->enq = 0;
		r->cycle ^= Cycle;
	}
}

static void
ringgo(Ring *r, int first)
{
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	r->trb[4*first + 3] ^= Cycle;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static void
bell(Xhci *c, int slot, int target)
{
	w32(c->db, 4*slot, target);
}

/* it's beyond use: nothing in memory is its any more */
static void
failed(Xhci *c)
{
	c->dead = 1;
	pcimaster(c->pci, 0);
	c->portevent = 1;
	wakeup(&c->portr);
}

static int
cmddone(void *a)
{
	return ((Xhci*)a)->cmddone;
}

static void
wait(int ms)
{
	Rendez r;

	memset(&r, 0, sizeof r);
	tsleepkeep(&r, return0, nil, ms);
}

/* the command under way is done, or -1. Notes don't hurry it */
static int
cmdwait(Xhci *c)
{
	u64 t;

	for(t = archns(); !c->cmddone; tsleepkeep(&c->cmdr, cmddone, c, Cmdms))
		if(archns() - t > (u64)Cmdms*1000000)
			return -1;
	return 0;
}

/* cmdl held: a command, and its completion code */
static int
cmd1(Xhci *c, u64 ptr, u32 ctl)
{
	u64 t;

	if(c->dead)
		return Cdead;
	ilock(&c->l);
	c->cmddone = 0;
	c->cmdpa = pagepa(c->cmd.page) + 16*c->cmd.enq;
	put(&c->cmd, ptr, 0, ctl, 0);
	bell(c, 0, 0);
	iunlock(&c->l);
	if(cmdwait(c) == 0)
		return c->cmdcode;
	/* a device that won't have an address can hold it up for ever: it's given up (4.6.1.2) */
	print("torch: %s: no answer to a command\n", c->hci.name);
	w64(c->op, Crcr, Crca);
	if(cmdwait(c) < 0){
		failed(c);
		return Cdead;
	}
	for(t = archns(); r32(c->op, Crcr) & Crcrr; )
		if(archns() - t > (u64)Cmdms*1000000){
			failed(c);
			return Cdead;
		}else
			wait(1);
	ilock(&c->l);
	w64(c->op, Crcr, ringat(&c->cmd));
	iunlock(&c->l);
	return c->cmdcode;
}

/* the same for an endpoint of a device's that still has its slot, or the device (n 0) */
static int
cmd(Xhci *c, Xdev *x, int n, u64 ptr, u32 ctl)
{
	int code;

	qlock(&c->cmdl);
	code = x->gone ? Cgone : cmd1(c, ptr, ctl | x->slot<<24 | n<<16);
	qunlock(&c->cmdl);
	return code;
}

static noreturn void
codeerror(char *what, int code)
{
	if(code == Cgone || code == Cdead)
		error(Ehungup);
	errorf("usb: %s: code %d", what, code);
}

/* word i of context n of an input context: the control context is 0, the slot's 1, an endpoint's n+1 */
static u32*
ctx(Xhci *c, Page *p, int n, int i)
{
	return (u32*)pageva(p) + c->ctxsize*n + i;
}

/* cmdl held: an input context that adds and drops these, and is otherwise the device as it is */
static void
input(Xhci *c, Xdev *x, u32 add, u32 drop)
{
	memset(pageva(x->in), 0, PGSIZE);
	*ctx(c, x->in, 0, 0) = drop;
	*ctx(c, x->in, 0, 1) = add;
	memmove(ctx(c, x->in, Sctx, 0), ctx(c, x->out, 0, 0), 4*c->ctxsize);
}

/* the transfer's over, as code says. c->l held */
static void
finish(Xep *x, int code)
{
	x->code = code;
	x->done = 1;
	x->busy = 0;
	wakeup(&x->rz);
}

static void
transferred(Xhci *c, volatile u32 *e)
{
	Xdev *d;
	Xep *x;
	u64 ptr;
	long got;
	int slot, n, k, code;

	slot = e[3]>>24;
	n = e[3]>>16 & 31;
	if(slot == 0 || slot > c->nslot || (d = c->slot[slot]) == nil || (x = d->ep[n]) == nil || !x->busy)
		return;
	code = e[2]>>24;
	ptr = e[0] | (u64)e[1]<<32;
	if(code == Cstopped || code == Cstoplen || code == Cstopshort)
		return;			/* it's being cancelled, by someone who'll see to it */
	/* which of its TRBs; one before them was the last transfer's, told of twice (4.10.1.1) */
	if(ptr < pagepa(x->r.page) || ptr >= pagepa(x->r.page) + PGSIZE){
		if(code != Csuccess && code != Cshort)
			finish(x, code);	/* some errors are told of with no TRB (4.11.3.1) */
		return;
	}
	k = ((int)((ptr - pagepa(x->r.page)) / 16) - x->first + Ntrb-1) % (Ntrb-1);
	if(k >= x->n)
		return;
	if(code != Csuccess && code != Cshort){
		finish(x, code);
		return;
	}
	if(code == Cshort || (k == x->n-1 && !x->cut)){
		for(got = 0, n = 0; n <= k; n++)
			got += x->len[n];
		if((e[2] & 0xffffff) <= x->len[k])
			got -= e[2] & 0xffffff;
		x->got = got;
		x->cut = 1;
	}
	if(k == x->n-1 || !x->ctl)
		finish(x, Csuccess);
}

/* whatever events there are. c->l held */
static void
events(Xhci *c)
{
	volatile u32 *e;

	for(;;){
		e = &c->ev.trb[4*c->evat];
		if((e[3] & Cycle) != c->ev.cycle)
			break;
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		switch(e[3]>>10 & 63){
		case Etransfer:
			transferred(c, e);
			break;
		case Ecommand:
			if((e[0] | (u64)e[1]<<32) != c->cmdpa || e[2]>>24 == Cringstop)
				break;		/* one that was given up, or that they've stopped */
			c->cmdcode = e[2]>>24;
			c->cmdslot = e[3]>>24;
			c->cmddone = 1;
			wakeup(&c->cmdr);
			break;
		case Eport:
			c->portevent = 1;
			wakeup(&c->portr);
			break;
		}
		if(++c->evat == Ntrb){		/* it has no link */
			c->evat = 0;
			c->ev.cycle ^= Cycle;
		}
	}
	w64(c->rt, Erdp, (pagepa(c->ev.page) + 16*c->evat) | Ehb);
}

static void
intr(Ureg *u, void *a)
{
	Xhci *c;

	USED(u);
	c = a;
	ilock(&c->l);
	w32(c->op, Usbsts, Eint|Pcd);
	w32(c->rt, Iman, Ip|Ie);
	events(c);
	iunlock(&c->l);
}

/* without interrupts: each tick */
static void
polled(void *a)
{
	Xhci *c;

	c = a;
	ilock(&c->l);
	events(c);
	iunlock(&c->l);
	c->poll.when = archns() + (u64)Pollms*1000000;
	timeradd(&c->poll);
}

/* where the next transfer goes, the controller told. Nothing is under way, and the endpoint is stopped or in error */
static int
setdeq(Xhci *c, Xdev *d, Xep *x, int n)
{
	u64 at;

	ilock(&c->l);
	at = ringat(&x->r);
	iunlock(&c->l);
	return cmd(c, d, n, at, Tsetdeq<<10);
}

/*
 * An endpoint whose transfer failed, or isn't wanted: stopped, and past it,
 * so that nothing of it is the controller's when this returns. One that was told of a transfer a
 * moment ago may not know it's running, and won't be stopped (4.6.9): it's asked again. One that
 * can't be stopped at all is a controller that's beyond use.
 */
static void
settle(Xhci *c, Xdev *d, Xep *x, int n)
{
	int i, code;

	for(i = 0; i < Settletries; i++){
		if((*ctx(c, d->out, n, 0) & 7) == Ephalted)
			cmd(c, d, n, 0, Tresetep<<10);
		else
			cmd(c, d, n, 0, Tstopep<<10);	/* if it's stopped, or in error, that's refused, and as well */
		code = setdeq(c, d, x, n);
		if(code == Csuccess || code == Cgone || code == Cdead)
			return;
		wait(1);
	}
	print("torch: %s: an endpoint won't stop\n", c->hci.name);
	failed(c);
}

static int
xepdone(void *a)
{
	return ((Xep*)a)->done;
}

/* what's in buf and after, n bytes of it, as TRBs that don't cross 64 KB (6.4.1). c->l held */
static void
putdata(Xep *x, uchar *buf, long n, int mps, int hold)
{
	uintptr pa;
	long k, left;

	pa = PADDR(buf);
	do{
		k = 64*KB - (pa & (64*KB - 1));
		if(k > n)
			k = n;
		n -= k;
		left = (n + mps - 1) / mps;		/* the TD size, packets to come (4.11.2.4) */
		put(&x->r, pa, k | (left < 31 ? left : 31)<<17, Tnormal<<10 | Isp | (n > 0 ? Chain : Ioc), hold);
		x->len[x->n++] = k;
		pa += k;
		hold = 0;
	}while(n > 0);
}

/* the transfer put on its ring, and begun. c->l held */
static void
start(Xhci *c, Xdev *d, Uep *ep, uchar *s, void *buf, long n, int in)
{
	Xep *x;
	u32 dir;

	x = ep->aux;

	x->first = x->r.enq;
	x->n = 0;
	x->cut = 0;
	x->got = 0;
	x->done = 0;
	x->ctl = s != nil;
	x->busy = 1;
	if(s == nil)
		putdata(x, buf, n, ep->desc.mps, 1);
	else{
		/* 6.4.1.2 */
		dir = n > 0 && in ? Dirin : 0;
		put(&x->r, s[0] | s[1]<<8 | s[2]<<16 | (u64)s[3]<<24 | (u64)(s[4] | s[5]<<8 | s[6]<<16 | (u32)s[7]<<24)<<32,
			8, Tsetup<<10 | Idt | (n == 0 ? 0 : in ? Trtin : Trtout), 1);
		x->len[x->n++] = 0;
		if(n > 0){
			/* at most Usbmaxctl, in a buffer of malloc's: in one piece */
			put(&x->r, PADDR(buf), n, Tdata<<10 | Isp | dir, 0);
			x->len[x->n++] = n;
		}
		put(&x->r, 0, 0, Tstatus<<10 | Ioc | (dir ? 0 : Dirin), 0);
		x->len[x->n++] = 0;
	}
	ringgo(&x->r, x->first);
	bell(c, d->slot, ep->n);
}

/* the transfer under way stopped, if it hasn't ended by itself meanwhile */
static void
cancel(Xhci *c, Xdev *d, Xep *x, int n)
{
	settle(c, d, x, n);
	ilock(&c->l);
	x->busy = 0;
	iunlock(&c->l);
}

static long
xhciio(Uep *ep, uchar *s, void *buf, long n, int in, u64 ms)
{
	Xhci *c;
	Xdev *d;
	Xep *x;
	int code;

	c = ep->d->hc->ctlr;
	d = ep->d->aux;
	x = ep->aux;
	if(n > Usbmaxio || (s != nil && n > Usbmaxctl))
		error(Ebadarg);
	ilock(&c->l);
	if(d->gone || x->closed || c->dead){
		iunlock(&c->l);
		error(Ehungup);
	}
	start(c, d, ep, s, buf, n, in);
	iunlock(&c->l);
	if(waserror()){
		cancel(c, d, x, ep->n);
		if(!x->done)
			nexterror();
		/* it ended as it was being cancelled: the note's remembered by whoever posted it, and this is its answer */
	}else{
		if(ms != 0)
			tsleep(&x->rz, xepdone, x, ms);
		else
			sleep(&x->rz, xepdone, x);
		poperror();
		if(!x->done){
			cancel(c, d, x, ep->n);
			if(!x->done)
				error(Etimedout);
		}
	}
	code = x->code;
	switch(code){
	case Csuccess:
		return x->got;
	case Cgone:
		error(Ehungup);
	}
	/* halted, or in error: the controller's end of it begun again; the device's, but for endpoint 0's, is for CLEAR_FEATURE */
	settle(c, d, x, ep->n);
	if(code == Cstall)
		error(Estalled);
	if(code == Cbabble)
		error("usb: the device sent too much");
	if(code == Cdata || code == Ctrb)
		errorf("usb: transfer: code %d", code);
	error("usb: the device doesn't answer");
}

static Xep*
newxep(void)
{
	Xep *x;

	if((x = malloc(sizeof *x)) == nil)
		return nil;
	if(newring(&x->r) < 0){
		free(x);
		return nil;
	}
	return x;
}

static void
freexep(Xep *x)
{
	freepage(x->r.page);
	free(x);
}

/* an endpoint's context (6.2.3) in the input context. cmdl held */
static void
epctx(Xhci *c, Xdev *d, Uep *ep, Xep *x, int n)
{
	enum { Eout = 0, Ein = 4 };
	u32 *e, type, mult, ival, esit, burst, avg;
	int speed, iv;

	speed = ep->d->speed;
	type = ep->desc.type;		/* 1 iso, 2 bulk, 3 interrupt; 4 more for in, and 4 is control */
	burst = speed >= Usuper ? ep->desc.burst : 0;
	mult = 0;
	ival = 0;
	esit = 0;
	avg = ep->desc.type == Epctl ? 8 : ep->desc.type == Epintr ? ep->desc.mps : 3*KB;	/* 4.14.1.1 */
	type = type == Epctl ? 4 : type + (ep->desc.in ? Ein : Eout);
	if(ep->desc.type == Epintr){
		/* 6.2.3.6: a power of two of 125 microseconds */
		iv = ep->desc.interval;
		if(speed >= Uhigh)
			ival = iv < 1 ? 0 : iv > 16 ? 15 : iv - 1;
		else{
			for(ival = 3; ival < 10 && 2<<ival <= 8*iv; ival++)
				;
		}
		if(speed == Uhigh)
			burst = ep->desc.mult < 3 ? ep->desc.mult : 0;
		esit = speed >= Usuper && ep->desc.esit != 0 ? (u32)ep->desc.esit : ep->desc.mps * (burst + 1);
	}
	e = ctx(c, d->in, n+1, 0);
	e[0] = ival<<16 | mult<<8 | (esit>>16)<<24;
	e[1] = 3<<1 | type<<3 | burst<<8 | (u32)ep->desc.mps<<16;	/* 3 tries */
	e[2] = ringat(&x->r);
	e[3] = ringat(&x->r)>>32;
	e[4] = avg | (esit & 0xffff)<<16;
}

/* cmdl held: how many contexts a device's slot says it has (6.2.2) */
static void
entries(Xhci *c, Xdev *d, int n)
{
	u32 *s;

	s = ctx(c, d->in, Sctx, 0);
	*s = (*s & ~(31U<<27)) | (u32)n<<27;
}

/* the last endpoint of d's that's there, but for without */
static int
lastep(Xdev *d, int without)
{
	int n;

	for(n = Nuep-1; n > 1; n--)
		if(d->ep[n] != nil && n != without)
			break;
	return n;
}

static void
xhciepopen(Uep *ep)
{
	Xhci *c;
	Xdev *d;
	Xep *x;
	int code, n;

	c = ep->d->hc->ctlr;
	d = ep->d->aux;
	n = ep->n;
	if((x = newxep()) == nil)
		error(Enomem);
	qlock(&c->cmdl);
	code = Cgone;
	if(!d->gone){
		input(c, d, 1<<0 | 1U<<n, 0);
		entries(c, d, n > lastep(d, 0) ? n : lastep(d, 0));
		epctx(c, d, ep, x, n);
		ilock(&c->l);
		d->ep[n] = x;
		iunlock(&c->l);
		code = cmd1(c, pagepa(d->in), Tconfigure<<10 | d->slot<<24);
	}
	if(code != Csuccess){
		ilock(&c->l);
		d->ep[n] = nil;
		iunlock(&c->l);
	}
	qunlock(&c->cmdl);
	if(code != Csuccess){
		freexep(x);
		if(code == Cbandwidth)
			error("usb: not enough bandwidth");
		codeerror("configure", code);
	}
	ep->aux = x;
}

static void
xhciepabort(Uep *ep)
{
	Xhci *c;
	Xep *x;
	int busy;

	c = ep->d->hc->ctlr;
	if((x = ep->aux) == nil)
		return;
	ilock(&c->l);
	x->closed = 1;
	busy = x->busy;
	iunlock(&c->l);
	if(busy)
		cmd(c, ep->d->aux, ep->n, 0, Tstopep<<10);
	ilock(&c->l);
	if(x->busy)
		finish(x, Cgone);
	iunlock(&c->l);
}

static void
xhciepclose(Uep *ep)
{
	Xhci *c;
	Xdev *d;
	Xep *x;

	c = ep->d->hc->ctlr;
	d = ep->d->aux;
	if((x = ep->aux) == nil)
		return;
	qlock(&c->cmdl);
	if(!d->gone && ep->n != 1){
		input(c, d, 1<<0, 1U<<ep->n);
		entries(c, d, lastep(d, ep->n));
		cmd1(c, pagepa(d->in), Tconfigure<<10 | d->slot<<24);
	}
	ilock(&c->l);
	d->ep[ep->n] = nil;
	iunlock(&c->l);
	qunlock(&c->cmdl);
	ep->aux = nil;
	freexep(x);
}

/* dropped, and added as new (4.6.8: what else leaves the toggle 0) */
static void
xhciepreset(Uep *ep)
{
	Xhci *c;
	Xdev *d;
	Xep *x;
	int code;

	c = ep->d->hc->ctlr;
	d = ep->d->aux;
	if((x = ep->aux) == nil)
		error(Ehungup);
	cmd(c, d, ep->n, 0, Tstopep<<10);	/* if it was halted, or never began, that's refused, and as well */
	qlock(&c->cmdl);
	code = Cgone;
	if(!d->gone){
		input(c, d, 1<<0 | 1U<<ep->n, 1U<<ep->n);
		entries(c, d, lastep(d, 0));
		epctx(c, d, ep, x, ep->n);
		code = cmd1(c, pagepa(d->in), Tconfigure<<10 | d->slot<<24);
	}
	qunlock(&c->cmdl);
	if(code != Csuccess)
		codeerror("reset", code);
}

static void
xhcimps0(Udev *u)
{
	Xhci *c;
	Xdev *d;
	int code;

	c = u->hc->ctlr;
	d = u->aux;
	qlock(&c->cmdl);
	code = Cgone;
	if(!d->gone){
		input(c, d, 1<<1, 0);
		epctx(c, d, u->ep[1], u->ep[1]->aux, 1);
		code = cmd1(c, pagepa(d->in), Tevaluate<<10 | d->slot<<24);
	}
	qunlock(&c->cmdl);
	if(code != Csuccess)
		codeerror("evaluate", code);
}

/* what a hub's slot says of it (6.2.2), which the controller needs for what's behind it */
static void
xhcihub(Udev *u, int nport, int ttt, int mtt)
{
	Xhci *c;
	Xdev *d;
	u32 *s;
	int code;

	c = u->hc->ctlr;
	d = u->aux;
	qlock(&c->cmdl);
	code = Cgone;
	if(!d->gone){
		input(c, d, 1<<0, 0);
		s = ctx(c, d->in, Sctx, 0);
		s[0] = (s[0] & ~(1U<<25)) | 1<<26 | (mtt ? 1<<25 : 0);
		s[1] = (s[1] & 0xffffff) | (u32)nport<<24;
		s[2] = (s[2] & ~(3U<<16)) | (u->speed == Uhigh ? (u32)ttt<<16 : 0);
		code = cmd1(c, pagepa(d->in), Tconfigure<<10 | d->slot<<24);
	}
	qunlock(&c->cmdl);
	if(code != Csuccess)
		codeerror("hub", code);
}

static void
freexdev(Xdev *d)
{
	for(int i = 0; i < Nuep; i++)
		if(d->ep[i] != nil)
			freexep(d->ep[i]);
	freepage(d->in);
	freepage(d->out);
	free(d);
}

/* a slot for the device, and an address on the bus (4.3) */
static void
xhciopen(Udev *u)
{
	Xhci *c;
	Xdev *d;
	u32 *s;
	int code;

	c = u->hc->ctlr;
	if((d = malloc(sizeof *d)) == nil)
		error(Enomem);
	d->in = newpage();
	d->out = newpage();
	d->ep[1] = newxep();
	if(d->in == nil || d->out == nil || d->ep[1] == nil){
		freexdev(d);
		error(Enomem);
	}
	qlock(&c->cmdl);
	code = cmd1(c, 0, Tenable<<10 | c->slottype[u->rootport]<<16);
	if(code == Csuccess && (c->cmdslot == 0 || c->cmdslot > c->nslot))
		code = Cdead;
	if(code == Csuccess){
		d->slot = c->cmdslot;
		((volatile u64*)pageva(c->dcbaa))[d->slot] = pagepa(d->out);
		*ctx(c, d->in, 0, 1) = 1<<0 | 1<<1;
		s = ctx(c, d->in, Sctx, 0);
		s[0] = u->route | u->speed<<20 | 1<<27;
		s[1] = u->rootport<<16;
		if(u->tthub != nil && u->tthub->aux != nil){
			s[0] |= u->tthub->mtt ? 1<<25 : 0;
			s[2] = ((Xdev*)u->tthub->aux)->slot | u->ttport<<8;
		}
		epctx(c, d, u->ep[1], d->ep[1], 1);
		ilock(&c->l);
		c->slot[d->slot] = d;
		iunlock(&c->l);
		code = cmd1(c, pagepa(d->in), Taddress<<10 | d->slot<<24);
		if(code != Csuccess){
			cmd1(c, 0, Tdisable<<10 | d->slot<<24);
			ilock(&c->l);
			c->slot[d->slot] = nil;
			iunlock(&c->l);
			((volatile u64*)pageva(c->dcbaa))[d->slot] = 0;
		}
	}
	qunlock(&c->cmdl);
	if(code != Csuccess){
		freexdev(d);
		codeerror("address", code);
	}
	u->ep[1]->aux = d->ep[1];
	u->aux = d;
}

static void
xhciclose(Udev *u)
{
	Xhci *c;
	Xdev *d;
	Xep *x;
	int i;

	c = u->hc->ctlr;
	d = u->aux;
	qlock(&c->cmdl);
	ilock(&c->l);
	d->gone = 1;
	iunlock(&c->l);
	/* what's under way is stopped before the slot goes (4.6.4) */
	for(i = 1; i < Nuep; i++)
		if((x = d->ep[i]) != nil && x->busy)
			cmd1(c, 0, Tstopep<<10 | d->slot<<24 | i<<16);
	cmd1(c, 0, Tdisable<<10 | d->slot<<24);
	ilock(&c->l);
	c->slot[d->slot] = nil;
	for(i = 1; i < Nuep; i++)
		if((x = d->ep[i]) != nil && x->busy)
			finish(x, Cgone);
	iunlock(&c->l);
	((volatile u64*)pageva(c->dcbaa))[d->slot] = 0;
	qunlock(&c->cmdl);
}

static void
xhcirelease(Udev *u)
{
	Xhci *c;
	Xdev *d;

	c = u->hc->ctlr;
	d = u->aux;
	qlock(&c->cmdl);		/* a device behind it may be being opened */
	u->aux = nil;
	qunlock(&c->cmdl);
	freexdev(d);
}

static u32
portsc(Xhci *c, int p)
{
	return r32(c->op, Portsc + Portstep*(p-1));
}

/* set these bits, the changes among them cleared, the rest left as it is: neutral zeroes in what writing would change (5.4.8) */
static void
portset(Xhci *c, int p, u32 bits)
{
	w32(c->op, Portsc + Portstep*(p-1), (portsc(c, p) & Pp) | bits);
}

/* the port enabled, by resetting it unless it's USB 3's, which enables itself (again: that wasn't enough): the device's speed, or -1 */
static int
enable(Xhci *c, int p, int again)
{
	u32 v;
	int ms, speed;

	if(c->usb3[p] && !again){
		for(ms = 0; (portsc(c, p) & Ped) == 0; ms += Pollms){
			if((portsc(c, p) & Ccs) == 0 || ms >= Linkms)
				return -1;
			wait(Pollms);
		}
	}else{
		portset(c, p, Pr|Prc|Pec);
		for(ms = 0; ((v = portsc(c, p)) & Pr) || (v & Ped) == 0; ms += Pollms){
			if((v & Ccs) == 0 || ms >= Resetms)
				return -1;
			wait(Pollms);
		}
		wait(Recoverms);
	}
	portset(c, p, Changes);
	speed = portsc(c, p)>>Pspeed & 15;
	return speed != 0 ? speed : -1;		/* 0: it has gone again */
}

/* something's plugged into port p: what it is */
static void
plugged(Xhci *c, int p)
{
	int i, n, speed;

	for(i = n = 0; i < Settlems && n < Bouncems; i += Pollms, n += Pollms){
		wait(Pollms);
		if(portsc(c, p) & Csc){
			portset(c, p, Csc);
			i = -Pollms;
		}
		if((portsc(c, p) & Ccs) == 0)
			return;
	}
	for(i = 0; i < Tries && (portsc(c, p) & Ccs); i++){
		speed = enable(c, p, i > 0);
		if(speed < 0){
			if(c->usb3[p]){
				portset(c, p, Wpr);	/* 4.19.5.1 */
				wait(Resetms);
			}
			continue;
		}
		if(waserror()){
			print("torch: %s: port %d: %s\n", c->hci.name, p, up->errstr);
			continue;
		}
		c->dev[p] = usbattach(&c->hci, nil, p, speed);
		poperror();
		return;
	}
	portset(c, p, Changes & ~Csc);	/* what the trying did */
	if(portsc(c, p) & Ccs)
		c->bad[p] = 1;
}

static void
port(Xhci *c, int p)
{
	u32 v;

	v = portsc(c, p);
	if(v & Changes)
		portset(c, p, v & Changes);
	if((v & (Csc|Ccs)) != Ccs || (v & Pec))
		c->bad[p] = 0;
	if(c->dev[p] != nil && ((v & (Csc|Ccs)) != Ccs || (v & Ped) == 0)){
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
	return ((Xhci*)a)->portevent;
}

static void
xhciproc(void *a)
{
	Xhci *c;
	u32 sts;
	int p;

	c = a;
	for(p = 1; p <= c->hci.nport; p++)
		if((portsc(c, p) & Pp) == 0)
			portset(c, p, Pp);
	for(;;){
		c->portevent = 0;
		sts = r32(c->op, Usbsts);
		if(!c->dead && (sts == ~0U || (sts & (Hse|Hce)))){
			print("torch: %s: it has failed: status %x\n", c->hci.name, sts);
			failed(c);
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

/* wait for bits of r to be all 0: spun for, since this is at boot */
static int
until0(volatile u8 *r, int off, u32 bits)
{
	u64 t;

	for(t = archns(); r32(r, off) & bits; archpause())
		if(archns() - t > (u64)Startms*1000000)
			return -1;
	return 0;
}

/* the extended capabilities: the controller taken from the firmware, and which ports are whose */
static int
excaps(Xhci *c)
{
	u32 off, v, w;
	int n, p;

	off = (r32(c->cap, Hccparams1) >> 16) * 4;
	for(n = 0; off != 0 && off + 16 <= c->size && n < 256; n++){
		v = r32(c->cap, off);
		if((v & 0xff) == Caplegacy){
			/* 4.22.1 */
			w32(c->cap, off, v | Osowns);
			if(until0(c->cap, off, Biosowns) < 0)
				print("torch: xhci: the firmware won't let it go\n");
			w = r32(c->cap, off + 4);
			w32(c->cap, off + 4, (w & ~Smimask) | Smiclear);
		}else if((v & 0xff) == Capproto){
			/* 7.2 */
			w = r32(c->cap, off + 8);
			for(p = w & 0xff; p > 0 && p < (int)((w & 0xff) + (w>>8 & 0xff)) && p <= Maxport; p++){
				c->usb3[p] = v>>24 >= 3;
				c->slottype[p] = r32(c->cap, off + 12) & 31;
			}
		}
		if((v>>8 & 0xff) == 0)
			break;
		off += (v>>8 & 0xff) * 4;
	}
	return 0;
}

static char*
reset(Xhci *c)
{
	u64 t;

	if(until0(c->op, Usbsts, Cnr) < 0)
		return "it isn't ready";
	w32(c->op, Usbcmd, r32(c->op, Usbcmd) & ~(u32)(Run|Inte));
	for(t = archns(); (r32(c->op, Usbsts) & Hch) == 0; archpause())
		if(archns() - t > (u64)Startms*1000000)
			return "it won't stop";
	w32(c->op, Usbcmd, Hcrst);
	for(t = archns(); archns() - t < 1000000; )	/* some don't answer for a moment */
		archpause();
	if(until0(c->op, Usbcmd, Hcrst) < 0 || until0(c->op, Usbsts, Cnr) < 0)
		return "it won't reset";
	return nil;
}

/* what it works in, given to it (4.2) */
static char*
setup(Xhci *c)
{
	u32 p2;
	u64 *a;
	int i;

	p2 = r32(c->cap, Hcsparams2);
	c->nscratch = (p2>>21 & 31)<<5 | p2>>27;
	c->dcbaa = newpage();
	c->erst = newpage();
	if(c->dcbaa == nil || c->erst == nil || newring(&c->ev) < 0 || newring(&c->cmd) < 0)
		return "no memory";
	if(c->nscratch > 0){
		/* their addresses are to be in one piece: 1023 at most, two pages */
		if((c->scratcharr = pagealloc(1, Okernel)) == nil)
			return "no memory";
		a = pageva(c->scratcharr);
		for(i = 0; i < c->nscratch; i++){
			if((c->scratch[i] = newpage()) == nil)
				return "no memory for its scratchpad";
			a[i] = pagepa(c->scratch[i]);
		}
		*(u64*)pageva(c->dcbaa) = pagepa(c->scratcharr);
	}
	w32(c->op, Config, c->nslot);
	w64(c->op, Dcbaap, pagepa(c->dcbaa));
	w64(c->op, Crcr, ringat(&c->cmd));
	/* one segment of events, the whole ring (6.5) */
	a = pageva(c->erst);
	a[0] = pagepa(c->ev.page);
	a[1] = Ntrb;
	w32(c->rt, Erstsz, 1);
	w64(c->rt, Erdp, pagepa(c->ev.page));
	w64(c->rt, Erstba, pagepa(c->erst));
	w32(c->rt, Imod, 0);
	return nil;
}

static void
giveup(Xhci *c, char *why)
{
	int i;

	print("torch: xhci %d.%d.%d: %s\n", c->pci->bdf >> 8, (c->pci->bdf >> 3) & 31, c->pci->bdf & 7, why);
	pcimaster(c->pci, 0);
	freepage(c->dcbaa);
	freepage(c->erst);
	freepage(c->ev.page);
	freepage(c->cmd.page);
	for(i = 0; i < Maxscratch; i++)
		freepage(c->scratch[i]);
	if(c->scratcharr != nil)
		pagefree(c->scratcharr);
	vunmap((void*)c->cap, c->size);
	free(c);
}

void
xhciprobe(Pcidev *p)
{
	static int nxhci;
	u32 p1, cc, db, rt, caplen;
	char *why;
	Xhci *c;

	if(p->ccrb != 0x0c || p->ccru != 0x03 || p->ccrp != 0x30)
		return;
	if(p->mem[0].io || p->mem[0].bar == 0 || p->mem[0].size < 0x1000)
		return;
	if((c = malloc(sizeof *c)) == nil)
		return;
	c->pci = p;
	c->size = p->mem[0].size < 64*KB ? p->mem[0].size : 64*KB;	/* 5.2.1 */
	pcienable(p);
	c->cap = vmap(p->mem[0].bar, c->size);
	if(c->cap == nil){
		free(c);
		return;
	}
	caplen = r32(c->cap, Caplength) & 0xff;
	p1 = r32(c->cap, Hcsparams1);
	cc = r32(c->cap, Hccparams1);
	db = r32(c->cap, Dboff) & ~3U;
	rt = r32(c->cap, Rtsoff) & ~31U;
	c->hci.nport = p1>>24;
	c->nslot = p1 & 0xff;
	if(c->nslot > Maxslot)
		c->nslot = Maxslot;
	if(c->hci.nport == 0 || c->nslot == 0 || caplen + Portsc + Portstep*c->hci.nport > c->size ||
	   db + 4*(c->nslot + 1) > c->size || rt + 0x40 > c->size){
		giveup(c, "its registers make no sense");
		return;
	}
	if((cc & Ac64) == 0 && npage > 4*GB/PGSIZE){
		giveup(c, "it can't reach all of memory");
		return;
	}
	c->op = c->cap + caplen;
	if((r32(c->op, Pagesize) & 1) == 0){
		giveup(c, "its pages aren't of 4 KB");
		return;
	}
	c->db = c->cap + db;
	c->rt = c->cap + rt;
	c->ctxsize = cc & Csz ? 16 : 8;
	excaps(c);
	if((why = reset(c)) != nil){
		giveup(c, why);
		return;
	}
	pcimaster(p, 1);	/* it may read what it's told of as it's told */
	if((why = setup(c)) != nil){
		giveup(c, why);
		return;
	}
	snprint(c->hci.name, sizeof c->hci.name, "xhci%d", nxhci);
	c->hci.ctlr = c;
	c->hci.open = xhciopen;
	c->hci.close = xhciclose;
	c->hci.release = xhcirelease;
	c->hci.mps0 = xhcimps0;
	c->hci.hub = xhcihub;
	c->hci.epopen = xhciepopen;
	c->hci.epabort = xhciepabort;
	c->hci.epclose = xhciepclose;
	c->hci.epreset = xhciepreset;
	c->hci.io = xhciio;
	if(kproc(c->hci.name, xhciproc, c) == nil){
		giveup(c, "no memory for its process");
		return;
	}
	nxhci++;
	c->intr = pciintrenable(p, intr, c, c->hci.name) == 0;
	if(!c->intr){
		c->poll.f = polled;
		c->poll.arg = c;
		c->poll.when = archns() + (u64)Pollms*1000000;
		timeradd(&c->poll);
	}
	w32(c->rt, Iman, Ip|Ie);
	w32(c->op, Usbcmd, Run|Inte);
	p->driver = c->hci.name;
	hciadd(&c->hci);
	print("torch: %s: %d ports, %d slots, %s\n", c->hci.name, c->hci.nport, c->nslot, c->intr ? p->intr : "polled");
}
