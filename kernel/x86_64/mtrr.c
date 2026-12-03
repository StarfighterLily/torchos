#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

/*
 * The MTRRs: which physical memory is RAM, to be cached, and which is
 * devices'. Each CPU has its own and all must say the same (Intel SDM vol.
 * 3, 12.11, "Memory Type Range Registers"; AMD APM vol. 2, 7.7), which is
 * firmware's to see to. Some see to the first CPU's only (the HP laptop's,
 * docs/hw/laptop.md), and the others then run with RAM uncached or, worse,
 * with their caches and the first's disagreeing. So each CPU's are compared
 * with the first's as it starts, and made the same. The page tables' types
 * (mmu.c's PAT) are over and above these.
 */

enum {
	Cpuidmtrr = 1<<12,	/* cpuid 1, edx */

	Cap	= 0x0fe,	/* MSRs (12.11.1, 12.11.2): bits 0 to 7, how many variable ranges; bit 8, there are fixed ones */
	Capfix	= 1<<8,
	Deftype	= 0x2ff,	/* the type of what no range covers; bit 10, the fixed ranges count; bit 11, any do */
	Deffix	= 1<<10,
	Defon	= 1<<11,
	Physbase = 0x200,	/* a variable range's base and type; the next MSR is its mask, with Rangeon */
	Rangeon	= 1<<11,

	Maxvar	= 32,
	Nfixed	= 11,

	/* AMD's (APM vol. 2, 7.9.1): while Moden is on, two more bits of each fixed range are seen, and written */
	Moden	= 1<<19,

	Cr0cd	= 1<<30,	/* no new lines in the cache */
	Cr0nw	= 1<<29,
	Cr4pge	= 1<<7,
};

#define Syscfg	0xc0010010U
#define Topmem2	0xc001001dU	/* where RAM past 4 GB ends, for SYSCFG to make it all cached */

static u32 fixedmsr[Nfixed] = {
	0x250, 0x258, 0x259, 0x268, 0x269, 0x26a, 0x26b, 0x26c, 0x26d, 0x26e, 0x26f,
};

typedef struct Mtrrs Mtrrs;
struct Mtrrs {
	u64	def;
	u64	fixed[Nfixed];
	u64	var[2*Maxvar];
};

static Mtrrs first;
static int have;		/* this machine has them */
static int nvar, nfixed;
static int amd;			/* and AMD's SYSCFG, which may be read */
static u64 firstsys[2];
static uchar sysdiffers[Maxmach];	/* CPUs whose SYSCFG or TOP_MEM2 isn't the first's: told of, and left */
static uchar differed[Maxmach];	/* CPUs whose weren't the first's, and were made so; 2: and then still weren't */

static inline void
wbinvd(void)
{
	__asm__ volatile("wbinvd" : : : "memory");
}

static void
get(Mtrrs *t)
{
	t->def = rdmsr(Deftype);
	for(int i = 0; i < nfixed; i++)
		t->fixed[i] = rdmsr(fixedmsr[i]);
	for(int i = 0; i < 2*nvar; i++)
		t->var[i] = rdmsr(Physbase + i);
}

static int
same(Mtrrs *a, Mtrrs *b)
{
	return a->def == b->def && memcmp(a->fixed, b->fixed, nfixed * sizeof a->fixed[0]) == 0 &&
		memcmp(a->var, b->var, 2*nvar * sizeof a->var[0]) == 0;
}

/*
 * The first CPU's, as firmware and the loader left them. On AMD's CPUs a
 * fixed range has two bits more, saying whether RAM is there at all; hidden,
 * as firmware should leave them, they're not changed by a write.
 */
void
mtrrinit(void)
{
	u32 ax, bx, cx, dx;
	u64 cap;
	int used;

	cpuid(1, 0, &ax, &bx, &cx, &dx);
	if((dx & Cpuidmtrr) == 0)
		return;
	cap = rdmsr(Cap);
	nvar = cap & 0xff;
	if(nvar > Maxvar)
		nvar = Maxvar;
	nfixed = cap & Capfix ? Nfixed : 0;
	amd = amdfamily() >= 0xf && !virtualised();
	if(amd){
		firstsys[0] = rdmsr(Syscfg);
		firstsys[1] = rdmsr(Topmem2);
		if(firstsys[0] & Moden){
			print("torch: mtrr: the fixed ranges are open: left alone\n");
			nfixed = 0;
		}
	}
	get(&first);
	have = 1;
	used = 0;
	for(int i = 0; i < nvar; i++)
		if(first.var[2*i + 1] & Rangeon)
			used++;
	print("torch: mtrr %d of %d ranges, %sothers type %llu\n", used, nvar, first.def & Defon ? "" : "off, ", first.def & 0xff);
	if(bootflag("debug", "mtrr"))
		for(int i = 0; i < nvar; i++)
			print("torch: mtrr %d: %#llx %#llx\n", i, first.var[2*i], first.var[2*i + 1]);
}

/*
 * The steps of 12.11.8, but for what it asks of the other CPUs: they have
 * the right ones already and go on. Nothing but this CPU's stack is written
 * here, and t is only read; what it has cached is written back first and last.
 */
static void
put(Mtrrs *t)
{
	u64 cr0, cr4;

	cr0 = getcr0();
	cr4 = getcr4();
	putcr0((cr0 | Cr0cd) & ~(u64)Cr0nw);
	wbinvd();
	putcr4(cr4 & ~(u64)Cr4pge);
	putcr3(getcr3());
	wrmsr(Deftype, t->def & ~(u64)(Defon|Deffix));
	for(int i = 0; i < nfixed; i++)
		wrmsr(fixedmsr[i], t->fixed[i]);
	for(int i = 0; i < 2*nvar; i++)
		wrmsr(Physbase + i, t->var[i]);
	wrmsr(Deftype, t->def);
	wbinvd();
	putcr3(getcr3());
	putcr0(cr0);
	putcr4(cr4);
}

/* a CPU just started, its interrupts off; it says nothing: mtrrsay does, on the first */
void
mtrrcpuinit(void)
{
	Mtrrs mine;

	if(!have || (rdmsr(Cap) & 0xff) < (u64)nvar)
		return;
	if(amd){
		sysdiffers[m->machno] = rdmsr(Syscfg) != firstsys[0] || rdmsr(Topmem2) != firstsys[1];
		if((firstsys[0] & Moden) == 0)
			wrmsr(Syscfg, rdmsr(Syscfg) & ~(u64)Moden);	/* as on the first, for the fixed ranges to be compared */
	}
	memset(&mine, 0, sizeof mine);
	get(&mine);
	if(same(&mine, &first))
		return;
	put(&first);
	get(&mine);
	differed[m->machno] = same(&mine, &first) ? 1 : 2;
}

void
mtrrsay(int cpu)
{
	if(sysdiffers[cpu])
		print("torch: mtrr: cpu %d's SYSCFG or TOP_MEM2 isn't the first's\n", cpu);
	if(differed[cpu])
		print("torch: mtrr: cpu %d's weren't the first's, and %s\n", cpu, differed[cpu] == 1 ? "are now" : "can't be made so");
}
