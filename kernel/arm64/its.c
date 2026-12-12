#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "fns.h"

/*
 * Message-signalled interrupts on AArch64: the GICv3's Interrupt
 * Translation Service (ARM IHI 0069H, chapter 5, "Locality-specific
 * Peripheral Interrupts and the ITS"; its registers 12.19, its commands
 * 5.3), or the GICv2m frame (the Devicetree binding "arm,gic-v2m-frame",
 * ARM's Server Base System Architecture appendix), which a GICv2 has and
 * a GICv3 without an ITS may.
 *
 * With the ITS a device writes an event number to GITS_TRANSLATER, and the
 * ITS knows the device by the requester ID the bus sends with the write,
 * made a DeviceID by the PCI host's msi-map (pci.c's pcimsiid). Tables in
 * memory we give it map (DeviceID, EventID) to an LPI, an interrupt ID from
 * 8192 on, and a collection, which says which redistributor takes it. LPIs
 * are configured by a table in memory too (a byte each: priority and
 * enable), and pend in another, a bit each, the redistributor's. Every LPI
 * goes to the first CPU, as SPIs do, through collection 0, so only its
 * redistributor has LPIs on. The tables are made at the first MSI, when
 * PCI's walk has found every device the device table must hold.
 *
 * Each table's register says, read back, whether the GIC snoops the CPU's
 * caches for it (its shareability kept, not made 0): where it doesn't, it's
 * made non-cacheable, and what the CPU writes there afterwards (commands,
 * LPIs' configuration) is cleaned to memory. Every table is cleaned once
 * it's zeroed, whatever it turns out to be.
 *
 * A v2m frame is simpler: a write of an SPI's number to its MSI_SETSPI_NS
 * raises that SPI, edge triggered, whichever device wrote.
 *
 * LPIs and the frame's SPIs are never given back, as x86-64's vectors
 * aren't: a driver keeps its device until the machine ends.
 */

/* GITS_BASER<n>, GITS_CBASER and the redistributor's PROPBASER and PENDBASER: their 64-bit fields (12.19, 12.11) */
#define Basevalid	(1ULL<<63)
#define Bwb		(7ULL<<59)	/* BASERs' inner cache: Normal, write-back, read- and write-allocate */
#define Bnc		(1ULL<<59)	/* Normal, non-cacheable */
#define Rwb		(7ULL<<7)	/* the same in PROPBASER and PENDBASER, bits 9:7 */
#define Rnc		(1ULL<<7)
#define Bish		(1ULL<<10)	/* inner shareable, bits 11:10 in all four */
#define Bshmask		(3ULL<<10)
#define Bpsmask		(3ULL<<8)	/* BASER's page size: 4, 16 or 64 KB */

enum {
	/* the ITS's registers (12.19) */
	Ictlr	= 0x0000,
	Ityper	= 0x0008,	/* 64 bits */
	Icbaser	= 0x0080,
	Icwriter = 0x0088,
	Icreadr	= 0x0090,
	Ibaser	= 0x0100,	/* eight, of 64 bits */
	Itranslater = 0x10040,	/* in the second 64 KB frame */
	Ienabled = 1<<0,
	Iquiescent = 1U<<31,	/* GITS_CTLR: nothing in flight, so its tables may change */
	Istalled = 1<<0,	/* GITS_CREADR: a command failed */
	Ipta	= 1<<19,	/* GITS_TYPER: collections name a redistributor by its address, not its number */
	Tdevice	= 1,		/* BASER's type, bits 58:56 */
	Tcollection = 4,

	/* the redistributor's (12.11) */
	Rctlr	= 0x0000,
	Rtyper	= 0x0008,
	Rpropbaser = 0x0070,
	Rpendbaser = 0x0078,
	Renlpis	= 1<<0,		/* GICR_CTLR */
	Rplpis	= 1<<0,		/* GICR_TYPER: physical LPIs */
	Dlpis	= 1<<17,	/* GICD_TYPER: LPIs at all */

	/* commands, 32 bytes each */
	Cmdsync	= 0x05,
	Cmapd	= 0x08,
	Cmapc	= 0x09,
	Cmapti	= 0x0a,
	Cinv	= 0x0c,
	Cmdsize	= 32,
	Queuesize = 4096,

	Lpibits	= 14,		/* LPIs 8192 to 16383: the fewest an implementation may have */
	/* an LPI's configuration byte (5.1.1): priority 7:2, bit 1 RES1, enable */
	Lpiprio	= 0xa0,		/* as gic.c's Prio */
	Lpires1	= 1<<1,
	Lpion	= 1<<0,
	Maxdev	= 64,		/* devices with an ITT */

	/* a v2m frame's */
	Vtyper	= 0x008,
	Vsetspi	= 0x040,
};

typedef struct Itsdev Itsdev;
struct Itsdev {
	u32	id;		/* DeviceID */
	u32	nevent;		/* events mapped so far */
	u32	maxevent;	/* how many its ITT holds */
};

static struct {
	Lock	lk;
	int	tried;		/* the first MSI looked: ITS or frame, or neither */
	int	ok;

	/* the ITS */
	uchar	*r;
	u64	pa;
	int	node;		/* in the device tree, which msi-map names */
	int	qnc;		/* the command queue isn't snooped */
	int	propnc;		/* nor the LPIs' configuration */
	uchar	*queue;
	u32	wrp;		/* where the next command goes */
	u64	rdbase;		/* how commands name the first CPU's redistributor, already in place (bits 51:16) */
	u8	*prop;		/* the LPI configuration table */
	u32	maxdevid;
	u32	ittentry;	/* bytes an ITT entry */
	int	eventbits;
	Itsdev	dev[Maxdev];
	int	ndev;
	int	nlpi;

	/* or the v2m frame */
	u64	v2mpa;
	int	spibase, nspi, nextspi;
} its;

/* from the caches to memory, for the GIC to read, if it doesn't snoop them (nc) */
static void
clean(void *va, usize n, int nc)
{
	uintptr a, line;

	if(nc){
		line = 4 << (sysrd(ctr_el0) >> 16 & 0xf);
		for(a = (uintptr)va & ~(line-1); a < (uintptr)va + n; a += line)
			__asm__ volatile("dc civac, %0" : : "r"(a) : "memory");
	}
	dsb(sy);
}

/* 4 KB << order of zeroes, in memory and in no cache; nil if there's none */
static void*
itsalloc(int order, u64 *pa)
{
	Page *pg;
	void *va;

	pg = pagealloc(order, Okernel);
	if(pg == nil)
		return nil;
	va = pageva(pg);
	memset(va, 0, PGSIZE << order);
	clean(va, PGSIZE << order, 1);
	*pa = pagepa(pg);
	return va;
}

static u64
rd64(uchar *base, int off)
{
	return *(volatile u64*)(base + off);
}

static void
wr64(uchar *base, int off, u64 v)
{
	*(volatile u64*)(base + off) = v;
}

/*
 * A table's register written cacheable and inner shareable, then as it
 * reads back: if the shareability didn't hold, the GIC doesn't snoop for
 * that table, which is made non-cacheable (wb and nc are the register's
 * encodings of each). 1 then.
 */
static int
setbase(uchar *base, int off, u64 v, u64 wb, u64 nc)
{
	wr64(base, off, v | wb | Bish);
	if((rd64(base, off) & Bshmask) == Bish)
		return 0;
	wr64(base, off, v | nc);
	return 1;
}

/* one command, waited for: -1 if the ITS stalled on it or never got to it, after which it's used no more */
static int
command(u64 d0, u64 d1, u64 d2, u64 d3)
{
	u64 *c, t, r;

	c = (u64*)(its.queue + its.wrp);
	c[0] = d0;
	c[1] = d1;
	c[2] = d2;
	c[3] = d3;
	clean(c, Cmdsize, its.qnc);
	its.wrp = (its.wrp + Cmdsize) % Queuesize;
	wr64(its.r, Icwriter, its.wrp);
	t = cycles();
	while(((r = rd64(its.r, Icreadr)) & 0xfffe0) != its.wrp){
		if((r & Istalled) || cycles() - t > cyclefreq){
			print("torch: its: command %#llx %s: no more MSIs\n", d0 & 0xff, (r & Istalled) ? "failed" : "not taken");
			its.ok = 0;
			return -1;
		}
	}
	return 0;
}

/*
 * A GITS_BASER table, flat, of n entries in pages of the size the ITS
 * accepts: 4 KB if it will, else what it says. -1 if there's no memory or
 * it's past what the register can say (256 pages: an indirect table
 * would be the way past that).
 */
static int
table(int i, u64 n)
{
	static u64 pgbytes[] = {4*KB, 16*KB, 64*KB, 64*KB};
	u64 b, v, pa, esize, bytes, ps;
	int order;

	b = rd64(its.r, Ibaser + 8*i);
	esize = (b >> 48 & 0x1f) + 1;
	ps = 0;
	for(int try = 0; try < 2; try++){
		bytes = (n * esize + pgbytes[ps] - 1) / pgbytes[ps] * pgbytes[ps];
		if(bytes / pgbytes[ps] > 256)
			return -1;
		for(order = 0; (PGSIZE << order) < bytes; order++)
			;
		if(itsalloc(order, &pa) == nil)
			return -1;
		v = Basevalid | (b & (7ULL<<56 | 0x1fULL<<48)) | (pa & 0xfffffffff000ULL) | ps << 8 | (bytes / pgbytes[ps] - 1);
		setbase(its.r, Ibaser + 8*i, v, Bwb, Bnc);
		if((rd64(its.r, Ibaser + 8*i) & Bpsmask) == ps << 8)
			return 0;
		/* a page size it won't have: memory of the size it will (what was given is lost, once) */
		ps = rd64(its.r, Ibaser + 8*i) >> 8 & 3;
	}
	return -1;
}

/* the ITS stopped, as its tables may change only then: firmware may have left it going; -1 if it won't stop */
static int
quiesce(void)
{
	volatile u32 *ctl;
	u64 t;

	ctl = (u32*)(its.r + Ictlr);
	if(*ctl & Ienabled)
		*ctl &= ~Ienabled;
	t = cycles();
	while(!(*ctl & Iquiescent))
		if(cycles() - t > cyclefreq)
			return -1;
	return 0;
}

/* the rest of the ITS, at the first MSI: its tables, and the first CPU's LPIs */
static int
itsinit(void)
{
	u64 typer, pa, rpa, v;
	uchar *rd;
	int type, ctl;

	if((rd = gicredist(0, &rpa)) == nil || !(gicdtyper() & Dlpis) || (gicdtyper() >> 19 & 0x1f) + 1 < Lpibits ||
	   !(rd64(rd, Rtyper) & Rplpis))
		return -1;
	if(*(volatile u32*)(rd + Rctlr) & Renlpis){
		/* firmware's tables, which can't be replaced while LPIs are on (12.11.2) */
		print("torch: its: LPIs already on\n");
		return -1;
	}
	if(quiesce() < 0){
		print("torch: its: won't stop\n");
		return -1;
	}
	typer = rd64(its.r, Ityper);
	its.ittentry = (typer >> 4 & 0xf) + 1;
	its.eventbits = (typer >> 8 & 0x1f) + 1;
	if(its.eventbits > 8)
		its.eventbits = 8;		/* 256 events: no more LPIs are given out */
	if(its.ittentry << its.eventbits > PGSIZE)
		its.eventbits = 31 - __builtin_clz(PGSIZE / its.ittentry);
	if(its.eventbits < 1)
		return -1;

	its.queue = itsalloc(0, &pa);
	if(its.queue == nil)
		return -1;
	its.qnc = setbase(its.r, Icbaser, Basevalid | (pa & 0xffffffffff000ULL), Bwb, Bnc);
	wr64(its.r, Icwriter, 0);

	/* the device table, as big as the DeviceIDs PCI's walk found for this ITS; collections, one */
	its.maxdevid = 0;
	for(Pcidev *p = pcilist; p != nil; p = p->next)
		if(pcimsiid(p->bdf, &v, &ctl) == 0 && ctl == its.node && v > its.maxdevid)
			its.maxdevid = v;
	if(its.maxdevid >= 1ULL << ((typer >> 13 & 0x1f) + 1))
		return -1;
	for(int i = 0; i < 8; i++){
		type = rd64(its.r, Ibaser + 8*i) >> 56 & 7;
		if(type == Tdevice && table(i, its.maxdevid + 1) < 0)
			return -1;
		if(type == Tcollection && table(i, 1) < 0)
			return -1;
	}

	/* the first CPU's redistributor: configuration (all off), pending (none), then LPIs on */
	its.prop = itsalloc(1, &pa);		/* 1 << Lpibits less the 8192 IDs below LPIs: 8 KB */
	if(its.prop == nil)
		return -1;
	its.propnc = setbase(rd, Rpropbaser, (pa & 0xffffffffff000ULL) | (Lpibits - 1), Rwb, Rnc);
	if(itsalloc(4, &pa) == nil || (pa & 0xffff) != 0)	/* 64 KB aligned, though 2 KB is used */
		return -1;
	setbase(rd, Rpendbaser, pa & 0xfffffffff0000ULL, Rwb, Rnc);
	dsb(sy);
	*(volatile u32*)(rd + Rctlr) |= Renlpis;
	dsb(sy);

	*(volatile u32*)(its.r + Ictlr) |= Ienabled;
	its.rdbase = (typer & Ipta) ? rpa & 0xfffffffff0000ULL : (rd64(rd, Rtyper) >> 8 & 0xffff) << 16;
	its.ok = 1;		/* for command, which clears it */
	if(command(Cmapc, 0, Basevalid | its.rdbase | 0, 0) < 0 || command(Cmdsync, 0, its.rdbase, 0) < 0)
		return -1;
	print("torch: its at %#llx, device ids to %u, %s\n", its.pa, its.maxdevid,
		its.qnc || its.propnc ? "not coherent" : "coherent");
	return 0;
}

/*
 * At boot, from gicinit, while mapping is safe: the ITS's registers, or
 * failing that a v2m frame's, as the device tree has them. The rest waits
 * for the first MSI, when intrmsi holds a spin lock.
 */
void
msiinit(void)
{
	u64 size;
	uchar *r;
	u32 t;
	int node;

	if(gicversion() == 3 && (node = dtfind("arm,gic-v3-its", -1)) >= 0 && dtreg(node, 0, &its.pa, &size) == 0 &&
	   size >= 0x20000 && (its.r = vmap(its.pa, 0x20000)) != nil){
		its.node = node;
		return;
	}
	if((node = dtfind("arm,gic-v2m-frame", -1)) < 0 || dtreg(node, 0, &its.v2mpa, &size) < 0 ||
	   (r = vmap(its.v2mpa, 0x1000)) == nil)
		return;
	t = *(volatile u32*)(r + Vtyper);
	vunmap(r, 0x1000);
	its.spibase = t >> 16 & 0x3ff;
	its.nspi = t & 0x3ff;
	if(its.spibase < 32 || its.nspi == 0)
		its.nspi = 0;
	else
		print("torch: gicv2m at %#llx, spis %d to %d\n", its.v2mpa, its.spibase, its.spibase + its.nspi - 1);
}

/* the ITT of the device with that DeviceID, made and mapped the first time; nil if there can't be one */
static Itsdev*
itsdev(u32 id)
{
	Itsdev *d;
	u64 pa;

	for(int i = 0; i < its.ndev; i++)
		if(its.dev[i].id == id)
			return &its.dev[i];
	if(its.ndev == Maxdev || id > its.maxdevid || itsalloc(0, &pa) == nil)
		return nil;
	d = &its.dev[its.ndev];
	d->id = id;
	d->nevent = 0;
	d->maxevent = 1U << its.eventbits;
	if(command(Cmapd | (u64)id << 32, its.eventbits - 1, Basevalid | (pa & 0xfffffffffff00ULL), 0) < 0)
		return nil;		/* the page is lost: the ITS is broken anyway */
	its.ndev++;
	return d;
}

static int
itsmsi(Pcidev *p, void (*f)(Ureg*, void*), void *arg, char *name, u64 *addr, u32 *data)
{
	Itsdev *d;
	u64 id;
	u32 lpi, ev;
	int ctl;

	if(p == nil || pcimsiid(p->bdf, &id, &ctl) < 0 || ctl != its.node || (d = itsdev(id)) == nil ||
	   d->nevent == d->maxevent || its.nlpi == Nlpi)
		return -1;
	lpi = Lpibase + its.nlpi;
	if(vectorenable(lpi, f, arg, name) < 0)
		return -1;
	its.nlpi++;
	ev = d->nevent++;
	its.prop[lpi - Lpibase] = Lpiprio | Lpires1 | Lpion;
	clean(&its.prop[lpi - Lpibase], 1, its.propnc);
	/* INV: the redistributor may hold the LPI's configuration from when it was off */
	if(command(Cmapti | id << 32, ev | (u64)lpi << 32, 0, 0) < 0 || command(Cinv | id << 32, ev, 0, 0) < 0 ||
	   command(Cmdsync, 0, its.rdbase, 0) < 0)
		return -1;
	*addr = its.pa + Itranslater;
	*data = ev;
	return 0;
}

static int
v2mmsi(void (*f)(Ureg*, void*), void *arg, char *name, u64 *addr, u32 *data)
{
	int spi;

	if(its.nextspi == its.nspi)
		return -1;
	spi = its.spibase + its.nextspi;
	if(vectorenable(spi, f, arg, name) < 0 || gicenable(spi, 0, 0) < 0)
		return -1;
	its.nextspi++;
	*addr = its.v2mpa + Vsetspi;
	*data = spi;
	return 0;
}

/*
 * A message-signalled interrupt for PCI function p (archfns.h): an LPI of
 * its own through the ITS, or an SPI through the v2m frame. -1 if the
 * machine has neither, or they've run out.
 */
int
intrmsi(Pcidev *p, void (*f)(Ureg*, void*), void *arg, char *name, u64 *addr, u32 *data)
{
	int r;

	ilock(&its.lk);
	if(!its.tried){
		its.tried = 1;
		if(its.r != nil){
			its.ok = itsinit() == 0;
			if(!its.ok)
				print("torch: its: not used\n");
		}else
			its.ok = its.nspi > 0;
	}
	r = -1;
	if(its.ok)
		r = its.r != nil ? itsmsi(p, f, arg, name, addr, data) : v2mmsi(f, arg, name, addr, data);
	iunlock(&its.lk);
	return r;
}
