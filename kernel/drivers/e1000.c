#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "net.h"

/*
 * Intel's 8254x gigabit Ethernet ("PCI/PCI-X Family of Gigabit Ethernet
 * Controllers Software Developer's Manual", 317453; section numbers are
 * its): VirtualBox's card, the 82540EM, and QEMU's -device e1000. The
 * later e1000e family is N10's.
 *
 * Two rings of descriptors, received frames and sent ones. A descriptor
 * is the device's from its head register up to the tail register; the
 * driver moves the tails, and the device sets DD in a descriptor when it
 * has done with it.
 *
 * These cards have no MSI as virtual machines make them: their interrupts
 * come by INTx. Where the firmware doesn't say which line that is (acpi=off)
 * the kernel process looks at the rings on each tick instead, which is why
 * they're long.
 */

enum {
	/* registers (13.2) */
	Ctrl	= 0x0000,
	Status	= 0x0008,
	Eerd	= 0x0014,
	Icr	= 0x00c0,
	Ims	= 0x00d0,
	Imc	= 0x00d8,
	Rctl	= 0x0100,
	Tctl	= 0x0400,
	Tipg	= 0x0410,
	Rdbal	= 0x2800,
	Rdbah	= 0x2804,
	Rdlen	= 0x2808,
	Rdh	= 0x2810,
	Rdt	= 0x2818,
	Tdbal	= 0x3800,
	Tdbah	= 0x3804,
	Tdlen	= 0x3808,
	Tdh	= 0x3810,
	Tdt	= 0x3818,
	Crcerrs	= 0x4000,
	Mpc	= 0x4010,	/* frames missed: no descriptors, or the FIFO full */
	Mta	= 0x5200,
	Ral	= 0x5400,
	Rah	= 0x5404,
	Nmta	= 128,
	Reglen	= 0x10000,

	/* Ctrl */
	Asde	= 1<<5,		/* speed from the PHY */
	Slu	= 1<<6,		/* set link up */
	Rst	= 1<<26,
	Phyrst	= 1<<31,
	Lrst	= 1<<3,
	Ilos	= 1<<7,
	Vme	= 1<<30,	/* strip VLAN tags */

	/* Status */
	Lu	= 1<<1,		/* link up */

	/* Eerd, as the 8254x but the 82541 and 82547 have it (13.4.4) */
	Eestart	= 1<<0,
	Eedone	= 1<<4,

	/* interrupts (13.4.17) */
	Itxdw	= 1<<0,
	Ilsc	= 1<<2,
	Irxdmt0	= 1<<4,
	Irxo	= 1<<6,
	Irxt0	= 1<<7,

	/* Rctl (13.4.22): with BSIZE and BSEX 0 a buffer is 2048 bytes */
	Ren	= 1<<1,
	Upe	= 1<<3,		/* take every unicast frame */
	Mpe	= 1<<4,		/* every multicast */
	Bam	= 1<<15,	/* broadcasts */
	Secrc	= 1<<26,	/* without the check sequence */
	Rbuf	= 2048,

	/* Tctl (13.4.33) */
	Ten	= 1<<1,
	Psp	= 1<<3,		/* pad short frames */
	Ct	= 15<<4,	/* tries at a collision */
	Cold	= 64<<12,	/* full duplex */

	Rav	= 1<<31,	/* Rah: address valid */

	/* a received descriptor's status and errors (3.2.3) */
	Rdd	= 1<<0,
	Reop	= 1<<1,
	Rerrs	= 1<<0 | 1<<1 | 1<<2 | 1<<4 | 1<<7,	/* CE SE SEQ CXE RXE */

	/* a sent one's command and status (3.3.3) */
	Teop	= 1<<0,
	Tifcs	= 1<<1,
	Trs	= 1<<3,
	Tdd	= 1<<0,

	Nrx	= 256,		/* both 16 bytes each, and a multiple of 8 of them (13.4.27) */
	Ntx	= 256,

	Vintel	= 0x8086,
	Idlems	= 1000,
	Pollms	= 10,
	Resetms	= 100,
	Eems	= 100,
};

typedef struct Rd Rd;
struct Rd {
	u64	addr;
	u16	len;
	u16	csum;
	u8	status;
	u8	errs;
	u16	special;
};

typedef struct Td Td;
struct Td {
	u64	addr;
	u16	len;
	u8	cso;
	u8	cmd;
	u8	status;
	u8	css;
	u16	special;
};

typedef struct E1000 E1000;
struct E1000 {
	Ether	ether;
	Pcidev	*pci;
	volatile u8 *r;
	int	intr;		/* interrupts come */
	Rendez	rz;
	int	kicked;		/* one has, since the process last looked */
	volatile Rd *rd;
	Block	*rx[Nrx];
	int	rdh;		/* the next descriptor the device will have filled */
	Lock	txl;		/* the rest */
	volatile Td *td;
	Block	*tx[Ntx];
	int	tdh, tdt;	/* sent but not freed: from tdh up to tdt */
	int	txwait;		/* frames wait for room */
	u32	rctl;
	u64	missed;
	u64	crcerrs;
};

static u32
r32(E1000 *c, int off)
{
	return *(volatile u32*)(c->r + off);
}

static void
w32(E1000 *c, int off, u32 v)
{
	*(volatile u32*)(c->r + off) = v;
}

/* txl held */
static void
reclaim(E1000 *c)
{
	while(c->tdh != c->tdt && (c->td[c->tdh].status & Tdd)){
		blockfree(c->tx[c->tdh]);
		c->tx[c->tdh] = nil;
		c->tdh = (c->tdh + 1) % Ntx;
	}
}

static void
transmit(Ether *e)
{
	volatile Td *d;
	E1000 *c;
	Block *b;
	int next, n;

	c = e->ctlr;
	n = 0;
	ilock(&c->txl);
	reclaim(c);
	for(;;){
		next = (c->tdt + 1) % Ntx;
		c->txwait = next == c->tdh;	/* one is left empty: all full would look like none */
		if(c->txwait || (b = etheroget(e)) == nil)
			break;
		d = &c->td[c->tdt];
		d->addr = PADDR(b->rp);
		d->len = BLEN(b);
		d->cso = 0;
		d->css = 0;
		d->special = 0;
		d->status = 0;
		d->cmd = Teop|Tifcs|Trs;
		c->tx[c->tdt] = b;
		c->tdt = next;
		n++;
	}
	if(n > 0){
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		w32(c, Tdt, c->tdt);
	}
	iunlock(&c->txl);
}

static void
intr(Ureg *u, void *a)
{
	E1000 *c;

	USED(u);
	c = a;
	if(r32(c, Icr) == 0)		/* reading it clears it */
		return;
	c->kicked = 1;
	wakeup(&c->rz);
}

static int
work(void *a)
{
	E1000 *c;

	c = a;
	return c->kicked || (c->rd[c->rdh].status & Rdd);
}

/* the frame in descriptor rdh, or nil if it's no good; the descriptor has a buffer again either way */
static Block*
receive(E1000 *c)
{
	volatile Rd *d;
	Block *b, *nb;
	int n;

	d = &c->rd[c->rdh];
	__atomic_thread_fence(__ATOMIC_SEQ_CST);	/* DD before the rest of it */
	b = c->rx[c->rdh];
	n = d->len;
	if((d->status & Reop) == 0 || (d->errs & Rerrs) || n > Rbuf){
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
	d->status = 0;
	if(b != nil)
		b->wp = b->rp + n;
	return b;
}

static void
status(E1000 *c)
{
	static int mbps[] = {10, 100, 1000, 1000};
	u32 s;

	s = r32(c, Status);
	c->ether.link = (s & Lu) != 0;
	c->ether.mbps = mbps[s>>6 & 3];
	c->missed += r32(c, Mpc);	/* they're cleared as they're read */
	c->crcerrs += r32(c, Crcerrs);
}

static void
e1000proc(void *a)
{
	E1000 *c;
	Block *b;
	int n;

	c = a;
	bigunlock();
	if(c->intr)
		w32(c, Ims, Itxdw|Ilsc|Irxdmt0|Irxo|Irxt0);
	for(;;){
		c->kicked = 0;
		for(n = 0; n < Etherround && (c->rd[c->rdh].status & Rdd); ){
			b = receive(c);
			n++;
			/* all but the one just filled are the device's: the tail is the last it may have */
			if(n % 16 == 0 || n == Etherround || (c->rd[(c->rdh + 1) % Nrx].status & Rdd) == 0){
				__atomic_thread_fence(__ATOMIC_SEQ_CST);
				w32(c, Rdt, c->rdh);
			}
			c->rdh = (c->rdh + 1) % Nrx;
			if(b != nil)
				etheriq(&c->ether, b);
		}
		status(c);
		transmit(&c->ether);
		etherturn(n == Etherround);
		if(n < Etherround)
			tsleepkeep(&c->rz, work, c, c->intr ? Idlems : Pollms);
	}
}

static int
start(Ether *e)
{
	char name[KNAMELEN];

	snprint(name, sizeof name, "k%s", e->name);
	return kproc(name, e1000proc, e->ctlr) != nil ? 0 : -1;
}

static void
promisc(Ether *e, int on)
{
	E1000 *c;

	c = e->ctlr;
	if(on)
		c->rctl |= Upe|Mpe;
	else
		c->rctl &= ~(Upe|Mpe);
	w32(c, Rctl, c->rctl);
}

static int
ifstat(Ether *e, char *buf, int n)
{
	E1000 *c;

	c = e->ctlr;
	return snprint(buf, n, "missed %llu\ncrc errors %llu\ninterrupts %s\n", c->missed, c->crcerrs,
		c->intr ? c->pci->intr : "none: polled");
}

/* word i of the EEPROM, or -1 */
static int
eeread(E1000 *c, int i)
{
	u64 t;
	u32 v;

	w32(c, Eerd, i<<8 | Eestart);
	for(t = archns(); ((v = r32(c, Eerd)) & Eedone) == 0; )
		if(archns() - t > (u64)Eems*1000000)
			return -1;
	return v >> 16;
}

/* wait for the reset to end: spun for, since this is at boot */
static int
reset(E1000 *c)
{
	u64 t;

	w32(c, Imc, ~0u);
	w32(c, Rctl, 0);
	w32(c, Tctl, Psp);
	r32(c, Status);
	w32(c, Ctrl, r32(c, Ctrl) | Rst);
	for(t = archns(); archns() - t < 2000000; )	/* 14.3: not to be touched for a microsecond */
		;
	while(r32(c, Ctrl) & Rst)
		if(archns() - t > (u64)Resetms*1000000)
			return -1;
	w32(c, Imc, ~0u);
	r32(c, Icr);
	return 0;
}

/* the address from the EEPROM, or what the firmware left in the card's first filter */
static int
address(E1000 *c)
{
	u32 lo, hi;
	int i, v;

	for(i = 0; i < 3; i++){
		if((v = eeread(c, i)) < 0)
			break;
		c->ether.ea[2*i] = v;
		c->ether.ea[2*i+1] = v>>8;
	}
	if(i < 3){
		lo = r32(c, Ral);
		hi = r32(c, Rah);
		for(i = 0; i < 4; i++)
			c->ether.ea[i] = lo >> 8*i;
		c->ether.ea[4] = hi;
		c->ether.ea[5] = hi >> 8;
	}
	for(i = 0; i < Eaddrlen; i++)
		if(c->ether.ea[i] != 0)
			return (c->ether.ea[0] & 1) ? -1 : 0;
	return -1;
}

static int
rings(E1000 *c)
{
	int i;

	c->rd = malloc(Nrx * sizeof c->rd[0]);	/* 4 KB each, so a page, as aligned as they need be */
	c->td = malloc(Ntx * sizeof c->td[0]);
	if(c->rd == nil || c->td == nil)
		return -1;
	for(i = 0; i < Nrx; i++){
		if((c->rx[i] = blockalloc(Rbuf)) == nil)
			return -1;
		c->rd[i].addr = PADDR(c->rx[i]->rp);
	}
	return 0;
}

static void
setup(E1000 *c)
{
	u32 ctrl;
	int i;

	ctrl = r32(c, Ctrl);
	w32(c, Ctrl, (ctrl | Slu | Asde) & ~(Lrst|Phyrst|Ilos|Vme));
	w32(c, Ral, c->ether.ea[0] | c->ether.ea[1]<<8 | c->ether.ea[2]<<16 | (u32)c->ether.ea[3]<<24);
	w32(c, Rah, c->ether.ea[4] | c->ether.ea[5]<<8 | Rav);
	for(i = 0; i < Nmta; i++)
		w32(c, Mta + 4*i, 0);

	w32(c, Rdbal, PADDR(c->rd));
	w32(c, Rdbah, (u64)PADDR(c->rd) >> 32);
	w32(c, Rdlen, Nrx * sizeof c->rd[0]);
	w32(c, Rdh, 0);
	w32(c, Rdt, Nrx - 1);
	w32(c, Tdbal, PADDR(c->td));
	w32(c, Tdbah, (u64)PADDR(c->td) >> 32);
	w32(c, Tdlen, Ntx * sizeof c->td[0]);
	w32(c, Tdh, 0);
	w32(c, Tdt, 0);
	w32(c, Tipg, 10 | 8<<10 | 6<<20);	/* 13.4.34, copper */
	w32(c, Tctl, Ten|Psp|Ct|Cold);
	c->rctl = Ren|Bam|Secrc;
	w32(c, Rctl, c->rctl);
}

static void
giveup(E1000 *c, char *why)
{
	int i;

	print("torch: e1000 %d.%d.%d: %s\n", c->pci->bdf >> 8, (c->pci->bdf >> 3) & 31, c->pci->bdf & 7, why);
	pcimaster(c->pci, 0);
	for(i = 0; i < Nrx; i++)
		blockfree(c->rx[i]);
	free((void*)c->rd);
	free((void*)c->td);
	vunmap((void*)c->r, Reglen);
	free(c);
}

void
e1000probe(Pcidev *p)
{
	/* 82540EM, 82545EM, 82545GM, 82543GC, 82546EB, as virtual machines and real cards have them (5.2) */
	static u16 ids[] = {0x100e, 0x100f, 0x1026, 0x1004, 0x1010};
	static char name[] = "e1000";
	E1000 *c;
	int i;

	if(p->vid != Vintel)
		return;
	for(i = 0; i < (int)nelem(ids) && ids[i] != p->did; i++)
		;
	if(i == nelem(ids) || p->mem[0].io || p->mem[0].bar == 0 || p->mem[0].size < Reglen)
		return;
	c = malloc(sizeof *c);
	if(c == nil)
		return;
	c->pci = p;
	pcienable(p);
	c->r = vmap(p->mem[0].bar, Reglen);
	if(c->r == nil){
		free(c);
		return;
	}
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
	kstrcpy(c->ether.model, "Intel 8254x", sizeof c->ether.model);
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
