#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "net.h"

/*
 * Realtek's gigabit Ethernet, as laptops have it: the RTL8168's PCI Express
 * family, of the 8169's line (the HP laptop's is an RTL8168E-VL,
 * docs/hw/laptop.md). "RTL8169S-32/64 Registers" is what Realtek published
 * (register names here are its); what's in the later chips and not there is
 * from OpenBSD's and FreeBSD's re(4) and rlreg.h, which came of Realtek's
 * own drivers.
 *
 * The RTL8139C+, a 100 Mb/s part, has the same rings and nearly the same
 * registers, and QEMU has one (-device rtl8139): it's here so that the rest
 * can be tested. Its interrupt is INTx's.
 *
 * Two rings of descriptors, received frames and sent ones, each with a bit
 * saying whose it is: there are no head and tail registers. The last in a
 * ring says so.
 */

enum {
	/* registers */
	Idr0	= 0x00,		/* the address, 6 bytes */
	Mar0	= 0x08,		/* multicast filter, 8 bytes */
	Tnpds	= 0x20,		/* the sent ring: low half, high half */
	Cr	= 0x37,		/* command, 8 bits */
	Tppoll	= 0x38,		/* "there's something to send", 8 bits; the 8139C+'s is elsewhere */
	Imr	= 0x3c,		/* interrupts wanted, 16 bits */
	Isr	= 0x3e,		/* interrupts that have come, 16 bits: ones written clear them */
	Tcr	= 0x40,
	Rcr	= 0x44,
	Cr9346	= 0x50,		/* 8 bits: Unlock lets the configuration be written, and Idr0 */
	Media8139 = 0x58,
	Phyar	= 0x60,
	Phystatus = 0x6c,	/* 8 bits */
	Mcu	= 0xd3,		/* 8 bits, 8168E-VL on */
	Tppoll8139 = 0xd9,
	Rms	= 0xda,		/* the longest frame to take, 16 bits */
	Cpcr	= 0xe0,		/* 16 bits: to be written before the rest */
	Rdsar	= 0xe4,		/* the received ring: low half, high half */
	Mtps	= 0xec,		/* 8 bits: where sending may begin, in 128 bytes (32 in the 8139C+) */
	Regmin	= 0x100,

	/* Cr */
	Stopreq	= 1<<7,		/* 8168C on: finish what's being received */
	Crrst	= 1<<4,
	Re	= 1<<3,
	Te	= 1<<2,

	Npq	= 1<<6,		/* Tppoll: the ordinary ring */

	/* Imr, Isr */
	Irok	= 1<<0,
	Irer	= 1<<1,
	Itok	= 1<<2,
	Iter	= 1<<3,
	Irdu	= 1<<4,		/* no descriptors to receive into */
	Ilink	= 1<<5,		/* the link changed (the 8139C+: as well as underruns) */
	Ifovw	= 1<<6,
	Iserr	= 1<<15,
	Iall	= Irok|Irer|Itok|Iter|Irdu|Ilink|Ifovw|Iserr,

	/* Tcr: burst without limit, the usual gap; and what chip it is, in the bits Hwrev */
	Tdma	= 7<<8,
	Txempty	= 1<<11,	/* 8168E-VL on: nothing left to send */
	Ifg	= 3<<24,
	Hwrev	= 0x7cc00000,

	/* Rcr: whose frames to take */
	Aap	= 1<<0,		/* anybody's */
	Apm	= 1<<1,		/* ours */
	Am	= 1<<2,		/* multicast */
	Ab	= 1<<3,		/* broadcast */
	Rdma	= 7<<8,
	Rbuf64	= 3<<11,	/* (the 8139C+'s other mode's) */
	Rthresh	= 7<<13,	/* a whole frame before any of it is moved */
	Earlyoff = 7<<11,	/* 8168E-VL, F: early receiving off */

	Unlock	= 0xc0,
	Oob	= 1<<7,		/* Mcu: management firmware has the receiver */

	/* Cpcr */
	Ctxenb	= 1<<0,
	Crxenb	= 1<<1,
	Cmrw	= 1<<3,
	Macstatoff = 1<<7,	/* 8168B on, instead of Crxenb */

	/* Phyar, and the PHY's registers: IEEE 802.3, 22.2.4; 31 is Realtek's, the page the rest are on */
	Phyflag	= 1<<31,
	Pbmcr	= 0,
	Pautoneg = 1<<12 | 1<<9,	/* negotiate, and begin again; and with no other bit, not powered down */
	Panar	= 4,
	Pall100	= 0x01e1,	/* 10 and 100, half and full duplex */
	Pgctl	= 9,
	Pgfull	= 1<<9,
	Ppage	= 31,

	/* Phystatus */
	Plink	= 1<<1,
	P10	= 1<<2,
	P100	= 1<<3,
	P1000	= 1<<4,

	/* Media8139 */
	M10	= 1<<3,
	Mnolink	= 1<<2,

	/* a descriptor's opts */
	Own	= 1U<<31,	/* it's the card's */
	Eor	= 1<<30,	/* the last in the ring */
	Fs	= 1<<29,	/* begins a frame */
	Ls	= 1<<28,	/* ends one */
	Rres	= 1<<21,	/* received with an error (the 8139C+'s is bit 20) */
	Rres8139 = 1<<20,

	Rbuf	= 2048,
	Crclen	= 4,

	Nrx	= 256,
	Ntx	= 256,
	N8139	= 64,		/* both rings' */

	Vrealtek = 0x10ec,
	D8168	= 0x8168,
	D8139	= 0x8139,
	Rev8139cp = 0x20,

	Idlems	= 1000,
	Pollms	= 10,
	Resetms	= 100,
	Phyms	= 5,
};

/* Tcr's Hwrev, and what the chip is called: those whose rings and quirks are as here (rlreg.h) */
enum {
	Evl	= 0x2c800000,
	Cplus	= 0x74800000,
};
static struct {
	u32	rev;
	char	*name;
} chips[] = {
	{0x28000000, "RTL8168D"},
	{0x28800000, "RTL8168DP"},
	{0x2c000000, "RTL8168E"},
	{Evl, "RTL8168E-VL"},
	{0x48000000, "RTL8168F"},
	{Cplus, "RTL8139C+"},
};

typedef struct Desc Desc;
struct Desc {
	u32	opts;
	u32	vlan;
	u64	addr;
};

typedef struct Rtl Rtl;
struct Rtl {
	Ether	ether;
	Pcidev	*pci;
	volatile u8 *r;
	usize	rsize;
	u32	rev;
	char	*chip;
	int	nrx, ntx;
	int	intr;		/* interrupts come */
	Rendez	rz;
	int	kicked;		/* one has, since the process last looked */
	volatile Desc *rd;
	Block	*rx[Nrx];
	int	rdh;		/* the next the card will have filled */
	Lock	txl;		/* the rest */
	volatile Desc *td;
	Block	*tx[Ntx];
	int	tdh, tdt;	/* sent but not freed: from tdh up to tdt */
	u32	rcr;
	u64	nodescs;
};

static u8
r8(Rtl *c, int off)
{
	return c->r[off];
}

static void
w8(Rtl *c, int off, u8 v)
{
	c->r[off] = v;
}

static u16
r16(Rtl *c, int off)
{
	return *(volatile u16*)(c->r + off);
}

static void
w16(Rtl *c, int off, u16 v)
{
	*(volatile u16*)(c->r + off) = v;
}

static u32
r32(Rtl *c, int off)
{
	return *(volatile u32*)(c->r + off);
}

static void
w32(Rtl *c, int off, u32 v)
{
	*(volatile u32*)(c->r + off) = v;
}

/* txl held */
static void
reclaim(Rtl *c)
{
	while(c->tdh != c->tdt && (c->td[c->tdh].opts & Own) == 0){
		blockfree(c->tx[c->tdh]);
		c->tx[c->tdh] = nil;
		c->tdh = (c->tdh + 1) % c->ntx;
	}
}

/*
 * Whatever is left to send is announced again each time: the card is known
 * to lose an announcement that comes as it finishes the frame before.
 */
static void
transmit(Ether *e)
{
	volatile Desc *d;
	Rtl *c;
	Block *b;
	int next, n;

	c = e->ctlr;
	ilock(&c->txl);
	reclaim(c);
	for(;;){
		next = (c->tdt + 1) % c->ntx;
		if(next == c->tdh || (b = etheroget(e)) == nil)	/* one is left empty: all full would look like none */
			break;
		n = BLEN(b);
		d = &c->td[c->tdt];
		d->addr = PADDR(b->rp);
		d->vlan = 0;
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		d->opts = Own | (c->tdt == c->ntx - 1 ? Eor : 0) | Fs | Ls | n;
		c->tx[c->tdt] = b;
		c->tdt = next;
	}
	if(c->tdh != c->tdt){
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		w8(c, c->rev == Cplus ? Tppoll8139 : Tppoll, Npq);
	}
	iunlock(&c->txl);
}

/*
 * An MSI is sent when the first bit of Isr that Imr asks for is set, or is
 * asked for: so nothing more is, till the process has acknowledged what
 * there was, looked, and asks again.
 */
static void
intr(Ureg *u, void *a)
{
	Rtl *c;
	u16 s;

	USED(u);
	c = a;
	s = r16(c, Isr);
	if(s == 0xffff || (s & Iall) == 0)		/* the card isn't there; or the line's another's */
		return;
	w16(c, Imr, 0);
	r16(c, Imr);		/* a shared line is to be let go of before the handler's done: the write has arrived */
	if(s & (Irdu|Ifovw))
		c->nodescs++;
	c->kicked = 1;
	wakeup(&c->rz);
}

static int
filled(Rtl *c)
{
	return (c->rd[c->rdh].opts & Own) == 0;
}

static int
work(void *a)
{
	Rtl *c;

	c = a;
	return c->kicked || filled(c);
}

/* the frame in descriptor rdh, or nil if it's no good; the descriptor has a buffer again, and is the card's, either way */
static Block*
receive(Rtl *c)
{
	volatile Desc *d;
	Block *b, *nb;
	u32 opts;
	int n;

	d = &c->rd[c->rdh];
	opts = d->opts;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);	/* Own before the frame */
	b = c->rx[c->rdh];
	n = opts & (c->rev == Cplus ? 0x1fff : 0x3fff);
	if((opts & (Fs|Ls)) != (Fs|Ls) || (opts & (c->rev == Cplus ? Rres8139 : Rres)) || n > Rbuf || n <= Crclen){
		__atomic_add_fetch(&c->ether.errs, 1, __ATOMIC_RELAXED);
		nb = b;
		b = nil;
	}else if((nb = blockalloc(Rbuf)) == nil){
		__atomic_add_fetch(&c->ether.overflows, 1, __ATOMIC_RELAXED);
		nb = b;
		b = nil;
	}
	c->rx[c->rdh] = nb;
	d->addr = PADDR(nb->rp);
	d->vlan = 0;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	d->opts = Own | (c->rdh == c->nrx - 1 ? Eor : 0) | Rbuf;
	c->rdh = (c->rdh + 1) % c->nrx;
	if(b != nil)
		b->wp = b->rp + n - Crclen;
	return b;
}

static void
status(Rtl *c)
{
	u8 s;

	if(c->rev == Cplus){
		s = r8(c, Media8139);
		c->ether.link = (s & Mnolink) == 0;
		c->ether.mbps = s & M10 ? 10 : 100;
		return;
	}
	s = r8(c, Phystatus);
	c->ether.link = (s & Plink) != 0;
	c->ether.mbps = s & P1000 ? 1000 : s & P100 ? 100 : s & P10 ? 10 : 0;
}

static void
rtlproc(void *a)
{
	Rtl *c;
	Block *b;
	int n;

	c = a;
	bigunlock();
	for(;;){
		c->kicked = 0;
		if(c->intr)
			w16(c, Isr, Iall);
		for(n = 0; n < Etherround && filled(c); n++)
			if((b = receive(c)) != nil)
				etheriq(&c->ether, b);
		status(c);
		transmit(&c->ether);
		etherturn(n == Etherround);
		if(n == Etherround)
			continue;
		if(c->intr)
			w16(c, Imr, Iall);
		tsleepkeep(&c->rz, work, c, c->intr ? Idlems : Pollms);
	}
}

static int
start(Ether *e)
{
	char name[KNAMELEN];

	snprint(name, sizeof name, "k%s", e->name);
	return kproc(name, rtlproc, e->ctlr) != nil ? 0 : -1;
}

static void
promisc(Ether *e, int on)
{
	Rtl *c;

	c = e->ctlr;
	if(on)
		c->rcr |= Aap|Am;
	else
		c->rcr &= ~(Aap|Am);
	w32(c, Rcr, c->rcr);
}

static int
ifstat(Ether *e, char *buf, int n)
{
	Rtl *c;

	c = e->ctlr;
	return snprint(buf, n, "chip %s\nno descriptors %llu\ninterrupts %s\n", c->chip, c->nodescs,
		c->intr ? c->pci->intr : "none: polled");
}

static void
spin(u64 ns)
{
	u64 t;

	for(t = archns(); archns() - t < ns; )
		;
}

/* a register of the PHY's written; the card does it, a bit at a time */
static int
phywrite(Rtl *c, int reg, u16 v)
{
	u64 t;

	w32(c, Phyar, Phyflag | reg<<16 | v);
	for(t = archns(); r32(c, Phyar) & Phyflag; )
		if(archns() - t > (u64)Phyms*1000000)
			return -1;
	spin(20000);	/* between one and the next, as Realtek's own drivers have it */
	return 0;
}

/* whatever the last system (asleep, waiting for a packet to wake it) left the link at */
static void
phyinit(Rtl *c)
{
	if(phywrite(c, Ppage, 0) < 0 || phywrite(c, Panar, Pall100) < 0 ||
	   phywrite(c, Pgctl, Pgfull) < 0 || phywrite(c, Pbmcr, Pautoneg) < 0)
		print("torch: rtl8169: its PHY doesn't answer\n");
}

/* nothing more received or sent, then a reset, spun for, since this is at boot */
static int
reset(Rtl *c)
{
	u64 t;

	w16(c, Imr, 0);
	w32(c, Rcr, r32(c, Rcr) & ~(Aap|Apm|Am|Ab));
	if(c->rev != Cplus){
		w8(c, Cr, Stopreq|Te|Re);
		if(c->rev >= Evl)
			for(t = archns(); (r32(c, Tcr) & Txempty) == 0 && archns() - t < (u64)Resetms*1000000; )
				;
		spin(1000000);
	}
	w8(c, Cr, Crrst);
	for(t = archns(); r8(c, Cr) & Crrst; )
		if(archns() - t > (u64)Resetms*1000000)
			return -1;
	w16(c, Isr, 0xffff);
	return 0;
}

static int
address(Rtl *c)
{
	int i, any;

	any = 0;
	for(i = 0; i < Eaddrlen; i++){
		c->ether.ea[i] = r8(c, Idr0 + i);
		any |= c->ether.ea[i];
	}
	return any == 0 || (c->ether.ea[0] & 1) ? -1 : 0;
}

static int
rings(Rtl *c)
{
	int i;

	c->rd = malloc(Nrx * sizeof c->rd[0]);	/* a page each: they're to be aligned to 256 bytes */
	c->td = malloc(Ntx * sizeof c->td[0]);
	if(c->rd == nil || c->td == nil)
		return -1;
	for(i = 0; i < c->nrx; i++){
		if((c->rx[i] = blockalloc(Rbuf)) == nil)
			return -1;
		c->rd[i].addr = PADDR(c->rx[i]->rp);
		c->rd[i].opts = Own | (i == c->nrx - 1 ? Eor : 0) | Rbuf;
	}
	c->td[c->ntx - 1].opts = Eor;
	return 0;
}

static void
setup(Rtl *c)
{
	w16(c, Cpcr, Ctxenb | Cmrw | (c->rev == Cplus ? Crxenb : Macstatoff));
	w32(c, Mar0, 0xffffffff);
	w32(c, Mar0 + 4, 0xffffffff);
	w32(c, Rdsar + 4, (u64)PADDR(c->rd) >> 32);
	w32(c, Rdsar, PADDR(c->rd));
	w32(c, Tnpds + 4, (u64)PADDR(c->td) >> 32);
	w32(c, Tnpds, PADDR(c->td));
	if(c->rev == Evl)
		w8(c, Mcu, r8(c, Mcu) & ~Oob);
	c->rcr = Rthresh | Rdma | Apm | Ab;
	if(c->rev == Evl || c->rev == 0x48000000)
		c->rcr |= Earlyoff;
	else if(c->rev == Cplus)
		c->rcr |= Rbuf64;
	if(c->rev != Cplus){
		w16(c, Rms, Rbuf);
		w32(c, Tcr, Ifg|Tdma);
	}
	w8(c, Mtps, 16);
	w8(c, Cr, Te|Re);
	if(c->rev == Cplus)		/* which ignores it till sending is on */
		w32(c, Tcr, Ifg|Tdma);
	w32(c, Rcr, c->rcr);
	if(c->rev != Cplus)
		phyinit(c);
}

static void
giveup(Rtl *c, char *why)
{
	int i;

	print("torch: rtl8169 %d.%d.%d: %s\n", c->pci->bdf >> 8, (c->pci->bdf >> 3) & 31, c->pci->bdf & 7, why);
	pcimaster(c->pci, 0);
	for(i = 0; i < Nrx; i++)
		blockfree(c->rx[i]);
	free((void*)c->rd);
	free((void*)c->td);
	vunmap((void*)c->r, c->rsize);
	free(c);
}

void
rtl8169probe(Pcidev *p)
{
	static char name[] = "rtl8169";
	char why[KNAMELEN];
	Rtl *c;
	int bar, i;

	if(p->vid != Vrealtek || (p->did != D8168 && (p->did != D8139 || p->rid < Rev8139cp)))
		return;
	for(bar = 0; bar < (int)nelem(p->mem); bar++)
		if(!p->mem[bar].io && p->mem[bar].bar != 0 && p->mem[bar].size >= Regmin)
			break;
	if(bar == nelem(p->mem))
		return;
	c = malloc(sizeof *c);
	if(c == nil)
		return;
	c->pci = p;
	pcienable(p);
	c->rsize = Regmin;
	c->r = vmap(p->mem[bar].bar, c->rsize);
	if(c->r == nil){
		free(c);
		return;
	}
	c->rev = p->did == D8139 ? Cplus : r32(c, Tcr) & Hwrev;
	for(i = 0; i < (int)nelem(chips) && chips[i].rev != c->rev; i++)
		;
	if(i == nelem(chips)){
		snprint(why, sizeof why, "revision %#x isn't known", c->rev);
		giveup(c, why);
		return;
	}
	c->chip = chips[i].name;
	c->nrx = c->rev == Cplus ? N8139 : Nrx;
	c->ntx = c->rev == Cplus ? N8139 : Ntx;
	if(reset(c) < 0){
		giveup(c, "it won't reset");
		return;
	}
	if(address(c) < 0){
		giveup(c, "it has no address");
		return;
	}
	if(rings(c) < 0){
		giveup(c, "no memory for its rings");
		return;
	}
	snprint(c->ether.model, sizeof c->ether.model, "Realtek %s", c->chip);
	c->ether.ctlr = c;
	c->ether.start = start;
	c->ether.transmit = transmit;
	c->ether.promisc = promisc;
	c->ether.ifstat = ifstat;
	if(etheradd(&c->ether) < 0){
		giveup(c, "left alone");
		return;
	}
	pcimaster(p, 1);
	setup(c);
	c->intr = pciintrenable(p, intr, c, name) == 0 || pcilineenable(p, intr, c, name) == 0;
	status(c);
	p->driver = c->ether.name;
}
