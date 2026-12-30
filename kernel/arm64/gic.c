#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "fns.h"

/*
 * The Generic Interrupt Controller, version 2 or 3 (ARM IHI 0048B, "GIC
 * Architecture Specification version 2.0"; ARM IHI 0069, "GIC v3 and v4"),
 * as the device tree describes it.
 *
 * Both have a distributor, which takes the shared peripheral interrupts
 * (SPIs, IDs 32 to 1019) and sends each to a CPU. Version 2 has a CPU
 * interface in memory beside it, whose distributor registers for the
 * per-CPU interrupts (SGIs 0-15, PPIs 16-31) are banked: each CPU sees its
 * own at the same address. Version 3 has a redistributor per CPU in memory
 * for those, and the CPU interface in system registers.
 *
 * Every interrupt is group 1 where there's a choice, all of one priority:
 * they don't preempt each other (handlers run with interrupts off anyway).
 * SPIs go to the first CPU.
 */

enum {
	/* distributor (both) */
	Dctlr	= 0x0000,
	Dtyper	= 0x0004,
	Digroupr = 0x0080,
	Disenabler = 0x0100,
	Dicenabler = 0x0180,
	Dicpendr = 0x0280,
	Dipriorityr = 0x0400,
	Ditargetsr = 0x0800,	/* v2 */
	Dicfgr	= 0x0c00,
	Dsgir	= 0x0f00,	/* v2 */
	Drouter	= 0x6000,	/* v3: 64 bits an SPI */
	Drwp	= 1U<<31,	/* v3 GICD_CTLR: a write is still taking effect */
	Dare	= 1<<4,		/* v3: affinity routing */
	Dgrp1a	= 1<<1,
	Dgrp1	= 1<<0,		/* v2, and v3's other view: enable */

	/* v2's CPU interface */
	Cctlr	= 0x0000,
	Cpmr	= 0x0004,
	Cbpr	= 0x0008,
	Ciar	= 0x000c,
	Ceoir	= 0x0010,

	/* v3's redistributor: RD_base, then SGI_base 64 KB on */
	Rtyper	= 0x0008,	/* 64 bits */
	Rwaker	= 0x0014,
	Rsgi	= 0x10000,
	Rlast	= 1<<4,		/* GICR_TYPER: the last in its region */
	Rvlpis	= 1<<1,		/* GICR_TYPER: v4's, twice the size */
	Rsleep	= 1<<1,		/* GICR_WAKER: ProcessorSleep */
	Rasleep	= 1<<2,		/* ChildrenAsleep */

};

enum {
	Prio	= 0xa0U,
	Pmr	= 0xf0,
	Maxintid = 1020,
};

static int version;
static uchar *dist;
static uchar *cpuif;		/* v2 */
static uchar *redist[Maxmach];	/* v3: each CPU's RD_base */
static u64 redistpa[Maxmach];
static u64 aff[Maxmach];	/* each CPU's MPIDR affinity */
static u8 v2mask[Maxmach];	/* v2: each CPU's interface, as a target bit */
static int nlines;		/* interrupt IDs the distributor has */
static Lock gicl;

static u32
rd(uchar *base, int off)
{
	return *(volatile u32*)(base + off);
}

static void
wr(uchar *base, int off, u32 v)
{
	*(volatile u32*)(base + off) = v;
}

static void
dwait(void)
{
	u64 t;

	t = cycles();
	while(version == 3 && (rd(dist, Dctlr) & Drwp))
		if(cycles() - t > cyclefreq)
			panic("gic: distributor doesn't finish a write");
}

static void*
mapreg(int node, int i)
{
	u64 pa, size;
	void *va;

	if(dtreg(node, i, &pa, &size) < 0)
		return nil;
	va = vmap(pa, size);
	if(va == nil)
		panic("gic: no memory to map its registers");
	return va;
}

/* v3: the redistributors' regions, mapped once */
static struct {
	uchar	*va;
	u64	pa;
	u64	size;
} rdregion[4];
static int nrdregion;
static u64 rdstride;

static void
mapredist(int node)
{
	u64 pa, size;
	u32 *p;
	int len;

	nrdregion = dtpropu32(node, "#redistributor-regions", 1);
	if(nrdregion > (int)nelem(rdregion))
		nrdregion = (int)nelem(rdregion);
	for(int i = 0; i < nrdregion; i++){
		if(dtreg(node, 1+i, &pa, &size) < 0){
			nrdregion = i;
			break;
		}
		rdregion[i].va = vmap(pa, size);
		rdregion[i].pa = pa;
		rdregion[i].size = size;
		if(rdregion[i].va == nil)
			panic("gic: no memory to map its registers");
	}
	if((p = dtprop(node, "redistributor-stride", &len)) != nil && len == 8)
		rdstride = dtcells(p, 2);
}

/* v3: this CPU's redistributor, by the affinity in its GICR_TYPER; and its physical address */
static uchar*
findredist(u64 a, u64 *pa)
{
	u64 typer, want, off;
	uchar *base;

	want = (a >> 32 & 0xff) << 24 | (a & 0xffffff);
	for(int i = 0; i < nrdregion; i++){
		base = rdregion[i].va;
		for(off = 0; off < rdregion[i].size; ){
			typer = *(volatile u64*)(base + off + Rtyper);
			if(typer >> 32 == want){
				*pa = rdregion[i].pa + off;
				return base + off;
			}
			if(typer & Rlast)
				break;
			off += rdstride != 0 ? rdstride : typer & Rvlpis ? 0x40000 : 0x20000;
		}
	}
	return nil;
}

static int
gicnode(void)
{
	static char *v2[] = {"arm,cortex-a15-gic", "arm,gic-400", "arm,cortex-a9-gic", "arm,cortex-a7-gic"};
	int node;

	if((node = dtfind("arm,gic-v3", -1)) >= 0){
		version = 3;
		return node;
	}
	for(int i = 0; i < (int)nelem(v2); i++)
		if((node = dtfind(v2[i], -1)) >= 0){
			version = 2;
			return node;
		}
	return -1;
}

void
gicinit(void)
{
	int node;

	node = gicnode();
	if(node < 0)
		panic("gic: the device tree names no GIC this kernel knows");
	dist = mapreg(node, 0);
	if(version == 2)
		cpuif = mapreg(node, 1);
	else
		mapredist(node);
	nlines = ((rd(dist, Dtyper) & 0x1f) + 1) * 32;
	if(nlines > Maxintid)
		nlines = Maxintid;

	wr(dist, Dctlr, 0);
	dwait();
	for(int i = 32; i < nlines; i += 32){
		wr(dist, Dicenabler + i/8, ~0U);
		wr(dist, Dicpendr + i/8, ~0U);
		wr(dist, Digroupr + i/8, version == 3 ? ~0U : 0);
	}
	for(int i = 32; i < nlines; i += 4)
		wr(dist, Dipriorityr + i, Prio * 0x01010101U);
	dwait();
	wr(dist, Dctlr, version == 3 ? Dare | Dgrp1a | Dgrp1 : Dgrp1);
	dwait();

	if(gicsetaff(0, mpidr()) < 0)
		panic("gic: this cpu's affinity (%#llx) is past what SGIs can reach", mpidr());
	giccpuinit();
	print("torch: gic v%d, %d interrupts\n", version, nlines);
	msiinit();
}

int
gicversion(void)
{
	return version;
}

u32
gicdtyper(void)
{
	return rd(dist, Dtyper);
}

/* for its.c: a CPU's redistributor and its physical address; nil on a v2, or before the CPU started */
uchar*
gicredist(int cpu, u64 *pa)
{
	*pa = redistpa[cpu];
	return version == 3 ? redist[cpu] : nil;
}

/* -1 if SGIs can't reach a CPU with that affinity */
int
gicsetaff(int cpu, u64 a)
{
	if(version == 3 && (a & 0xff) > 15 && !(sysrd(icc_ctlr_el1) & 1<<18))
		return -1;		/* RSS: no range selector */
	aff[cpu] = a;
	return 0;
}

u64
archcpuid(int i)
{
	return aff[i];
}

/* this CPU's interface, and its own interrupts: the SGIs on, the PPIs off until asked for */
void
giccpuinit(void)
{
	uchar *r, *sgi;
	u64 t;
	int me;

	me = m->machno;
	if(version == 2){
		v2mask[me] = rd(dist, Ditargetsr) & 0xff;	/* banked: this CPU's own bit */
		wr(dist, Dicenabler, 0xffff0000);
		wr(dist, Disenabler, 0x0000ffff);
		for(int i = 0; i < 32; i += 4)
			wr(dist, Dipriorityr + i, Prio * 0x01010101U);
		wr(cpuif, Cpmr, Pmr);
		wr(cpuif, Cbpr, 0);
		wr(cpuif, Cctlr, 1);
		return;
	}
	r = findredist(aff[me], &redistpa[me]);
	if(r == nil)
		panic("gic: no redistributor for cpu %d (mpidr %#llx)", me, aff[me]);
	redist[me] = r;
	wr(r, Rwaker, rd(r, Rwaker) & ~Rsleep);
	t = cycles();
	while(rd(r, Rwaker) & Rasleep)
		if(cycles() - t > cyclefreq)
			panic("gic: cpu %d's redistributor won't wake", me);
	sgi = r + Rsgi;
	wr(sgi, Digroupr, ~0U);
	wr(sgi, Dicenabler, 0xffff0000);
	wr(sgi, Disenabler, 0x0000ffff);
	for(int i = 0; i < 32; i += 4)
		wr(sgi, Dipriorityr + i, Prio * 0x01010101U);

	/* the CPU interface's system registers (IHI 0069, 12.2) */
	syswr(icc_sre_el1, sysrd(icc_sre_el1) | 1);
	isb();
	syswr(icc_pmr_el1, Pmr);
	syswr(icc_bpr1_el1, 0);
	syswr(icc_ctlr_el1, 0);
	syswr(icc_igrpen1_el1, 1);
	isb();
}

/*
 * Let intid in, as level or edge triggered: an SPI to cpu, a PPI on this
 * CPU (which each that wants it must ask for). -1 if there's no such
 * interrupt.
 */
int
gicenable(int intid, int level, int cpu)
{
	uchar *base;
	u32 cfg;
	int reg, bit;

	if(intid < 16 || intid >= nlines)
		return -1;
	ilock(&gicl);
	base = intid < 32 && version == 3 ? redist[m->machno] + Rsgi : dist;
	reg = Dicfgr + intid/16*4;
	bit = 2*(intid % 16) + 1;
	cfg = rd(base, reg);
	cfg = level ? cfg & ~(1U<<bit) : cfg | 1U<<bit;
	if(intid >= 32){
		/* an SPI's configuration and target change only while it's off */
		wr(base, Dicenabler + intid/32*4, 1U << intid%32);
		dwait();
		wr(base, reg, cfg);
		if(version == 3)
			*(volatile u64*)(dist + Drouter + 8*intid) = (aff[cpu] >> 32 & 0xff) << 32 | (aff[cpu] & 0xffffff);
		else
			*(volatile u8*)(dist + Ditargetsr + intid) = v2mask[cpu];
	}else if(intid >= 16)
		wr(base, reg, cfg);
	wr(base, Disenabler + intid/32*4, 1U << intid%32);
	dwait();
	iunlock(&gicl);
	return 0;
}

/* an acknowledged interrupt's ID: v3's are 24 bits, for LPIs; v2's IAR has an SGI's sender above its 10 */
u32
gicintid(u32 iar)
{
	return version == 3 ? iar & 0xffffff : iar & 0x3ff;
}

u32
gicack(void)
{
	if(version == 2)
		return rd(cpuif, Ciar);
	return sysrd(icc_iar1_el1);
}

/* v2's IAR has the CPU that sent an SGI in bits 12:10: EOIR wants them back */
void
giceoi(u32 iar)
{
	if(version == 2)
		wr(cpuif, Ceoir, iar);
	else
		syswr(icc_eoir1_el1, iar);
}

void
gicsgi(int cpu, int sgi)
{
	u64 a;

	dsb(ishst);		/* what the other CPU is to see, before it's told to look */
	if(version == 2){
		wr(dist, Dsgir, (u32)v2mask[cpu] << 16 | sgi);
		return;
	}
	/*
	 * ICC_SGI1R_EL1: Aff3 55:48, the range selector 47:44, Aff2 39:32,
	 * INTID 27:24, Aff1 23:16, then a bit for Aff0 among the sixteen the
	 * range selects (an Aff0 past 15 wants ICC_CTLR_EL1.RSS: gicinit
	 * refuses such a CPU without it).
	 */
	a = aff[cpu];
	syswr(icc_sgi1r_el1, (a >> 32 & 0xff) << 48 | (a >> 4 & 0xf) << 44 | (a >> 16 & 0xff) << 32 | (u64)sgi << 24 |
		(a >> 8 & 0xff) << 16 | 1ULL << (a & 0xf));
	isb();
}
