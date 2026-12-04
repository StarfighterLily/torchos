#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "fns.h"

/*
 * The page tables (ARM ARM D8, "The AArch64 Virtual Memory System
 * Architecture"): a 4 KB granule and 48-bit addresses, so four levels of
 * 512 entries, each indexed by nine more bits of the address, as on
 * x86-64. Here as there a level is numbered from the bottom, 0 a 4 KB page
 * (ARM's level 3), 3 the root (ARM's level 0); an entry at levels 1 and 2
 * may be a block of 1 GB or 2 MB.
 *
 * Two roots: TTBR1_EL1's for the kernel's half, built here from nothing as
 * x86-64's mmu.c does (the direct map at KZERO, the image at its link
 * address, VMAP empty for kmap), and TTBR0_EL1's for the user's, each
 * process's own, a cache of its segments filled by putmmu. A CPU in no
 * process has an empty one. User mappings are not global, so all of them
 * go with one TLBI by ASID (every process is ASID 0: giving each its own
 * is a later saving).
 *
 * Memory types are three, by MAIR_EL1's index: normal write-back,
 * Device-nGnRnE (registers), and normal non-cacheable (Mapcombine: the
 * framebuffer, which a display reads behind the caches' back).
 *
 * The direct map is of memory alone. A PC's MTRRs make what's really a
 * device uncached however it's mapped, but ARM has no such thing: a
 * device's registers mapped as normal memory may be read speculatively,
 * and mapped twice with two types is a mismatch (ARM ARM B2.8). So a
 * range the loader calls reserved, which on UEFI includes the flash and
 * the RTC, isn't in it; the device tree, which may be in one, is mapped on
 * its own.
 */

enum {
	PTEvalid = 1<<0,
	PTEtable = 1<<1,	/* levels 1-3 of ARM's: points to a table; at its level 3, a page. Clear: a block */
	PTEuser	= 1<<6,		/* AP[1]: EL0 may */
	PTEro	= 1<<7,		/* AP[2]: read-only */
	PTEish	= 3<<8,		/* inner shareable */
	PTEaf	= 1<<10,	/* accessed: set, or the first access faults */
	PTEng	= 1<<11,	/* not global: the ASID's */

	Anormal	= 0,		/* MAIR_EL1's indices */
	Adevice	= 1,
	Anc	= 2,

	Nlevel	= 4,
};

#define PTEattr(i)	((u64)(i)<<2)
#define PTEpxn	(1ULL<<53)
#define PTEuxn	(1ULL<<54)
#define PTEaddr	0x0000fffffffff000ULL
#define LVLSIZE(l)	(PGSIZE << (9*(l)))
#define MAIR	(0xffULL<<8*Anormal | 0x00ULL<<8*Adevice | 0x44ULL<<8*Anc)
#define SCTLR	0x30d0199dULL	/* head.S's: MMU, caches, stack alignment checked, EL0's WFI and cache operations trapped, the RES1 bits */

static u64 *root;	/* the kernel's: TTBR1_EL1's */
static u64 *uroot0;	/* an empty user half */
static u64 *idroot;	/* a user half with ttbrswitch where it is in physical memory, for the switch */
static u64 tcr;
static int frozen;
static Lock kmaplock;

/*
 * Devices mapped before mmuinit (the console's UART), in the loader's
 * tables at their direct-map addresses, from pages of our own: mmuinit maps
 * them again in the kernel's.
 */
static struct {
	u64	pa;
	usize	size;
} early[Maxearly];
static int nearly;
static uchar earlypages[2*Maxearly][PGSIZE] __attribute__((aligned(PGSIZE)));
static int nearlypages;

void ttbrswitch(u64 mair, u64 tcr, u64 ttbr1, u64 sctlr);

/* where something of the image is in physical memory */
static u64
imagepa(void *va)
{
	return bootinfo->kpa + ((uintptr)va - (uintptr)text);
}

static u64*
walkpt(u64 *t, uintptr va, int level, int alloc, Page **list)
{
	u64 *e;
	Page *p;

	for(int l = Nlevel-1;; l--){
		e = &t[(va >> (PGSHIFT + 9*l)) & 0x1ff];
		if(l == level)
			return e;
		if(!(*e & PTEvalid)){
			if(!alloc)
				return nil;
			if(l == Nlevel-1 && t == root && frozen)
				panic("mmu: a new top-level entry for %#lx after processes began", va);
			if((p = pagealloc(0, list != nil ? Ouser : Okernel)) == nil)
				return nil;
			memset(pageva(p), 0, PGSIZE);
			if(list != nil){
				p->next = *list;
				*list = p;
			}
			dsb(ishst);
			*e = pagepa(p) | PTEvalid | PTEtable;
		}else if(!(*e & PTEtable))
			return nil;		/* a block */
		t = KADDR(*e & PTEaddr);
	}
}

static u64*
walk(uintptr va, int level, int alloc)
{
	return walkpt(root, va, level, alloc, nil);
}

static u64
pteflags(int prot)
{
	u64 f;

	f = PTEvalid | PTEtable | PTEaf | PTEuxn;
	if(!(prot & Mapwrite))
		f |= PTEro;
	if(!(prot & Mapexec))
		f |= PTEpxn;
	if(prot & Mapuncached)
		f |= PTEattr(Adevice);
	else if(prot & Mapcombine)
		f |= PTEattr(Anc) | PTEish;
	else
		f |= PTEattr(Anormal) | PTEish;
	return f;
}

/* this CPU forgets what it had of va in any address space */
static void
tlbforget(uintptr va)
{
	dsb(ishst);
	__asm__ volatile("tlbi vaae1, %0" : : "r"((va >> PGSHIFT) & ((1ULL<<44)-1)) : "memory");
	dsb(nsh);
	isb();
}

static void
unmap(uintptr va, usize size)
{
	u64 *e;

	for(uintptr a = va; a < va + size; a += PGSIZE){
		e = walk(a, 0, 0);
		if(e == nil)
			continue;
		*e = 0;
		tlbforget(a);
	}
}

void
kunmap(uintptr va, usize size)
{
	ilock(&kmaplock);
	unmap(va, size);
	iunlock(&kmaplock);
}

int
kmap(uintptr va, uintptr pa, usize size, int prot)
{
	u64 *e, f;

	f = pteflags(prot);
	ilock(&kmaplock);
	for(usize off = 0; off < size; off += PGSIZE){
		e = walk(va + off, 0, 1);
		if(e == nil){
			unmap(va, off);
			iunlock(&kmaplock);
			return -1;
		}
		*e = (pa + off) | f;
		tlbforget(va + off);
	}
	iunlock(&kmaplock);
	return 0;
}

static uintptr
lookup(u64 *t, uintptr va)
{
	u64 e;

	for(int l = Nlevel-1;; l--){
		e = t[(va >> (PGSHIFT + 9*l)) & 0x1ff];
		if(!(e & PTEvalid))
			return ~0UL;
		if(l == 0 || !(e & PTEtable))
			return (e & PTEaddr & ~(LVLSIZE(l)-1)) | (va & (LVLSIZE(l)-1));
		t = KADDR(e & PTEaddr);
	}
}

uintptr
kmappa(uintptr va)
{
	return lookup(root, va);
}

/*
 * A device's registers at KADDR(pa), uncached, in whatever tables
 * TTBR1_EL1 has now: the loader's until mmuinit, whose memory type for
 * devices is found in its MAIR_EL1 (an index left 0 is Device-nGnRnE).
 * 2 MB blocks, from pages of our own. nil if it can't be done.
 */
void*
earlymap(u64 pa, usize size)
{
	u64 *t, *e, mair, a, base;
	int idx, l;

	if(root != nil){
		if(kmap((uintptr)KADDR(PGTRUNC(pa)), PGTRUNC(pa), PGROUND(pa + size) - PGTRUNC(pa), Mapuncached|Mapwrite) < 0)
			return nil;
		return KADDR(pa);
	}
	if(nearly == Maxearly)
		return nil;
	mair = sysrd(mair_el1);
	for(idx = 0; idx < 8 && (mair >> 8*idx & 0xff) != 0; idx++)
		;
	if(idx == 8)
		return nil;
	base = sysrd(ttbr1_el1) & PTEaddr;
	for(a = pa & ~(LVLSIZE(1)-1); a < pa + size; a += LVLSIZE(1)){
		t = KADDR(base);
		for(l = Nlevel-1; l > 1; l--){
			e = &t[((uintptr)KADDR(a) >> (PGSHIFT + 9*l)) & 0x1ff];
			if(!(*e & PTEvalid)){
				if(nearlypages == nelem(earlypages))
					return nil;
				memset(earlypages[nearlypages], 0, PGSIZE);
				dsb(ishst);
				*e = bootinfo->kpa + ((uintptr)earlypages[nearlypages++] - (uintptr)text) | PTEvalid | PTEtable;
			}else if(!(*e & PTEtable))
				return nil;
			/* our pages are in the image, reached through the direct map like the loader's */
			t = (u64*)((uintptr)KADDR(*e & PTEaddr));
		}
		e = &t[((uintptr)KADDR(a) >> (PGSHIFT + 9)) & 0x1ff];
		if(*e & PTEvalid)
			continue;		/* there already: an earlier call's */
		*e = a | PTEvalid | PTEaf | PTEattr(idx) | PTEpxn | PTEuxn;
	}
	dsb(ishst);
	__asm__ volatile("tlbi vmalle1" : : : "memory");
	dsb(nsh);
	isb();
	early[nearly].pa = pa;
	early[nearly].size = size;
	nearly++;
	return KADDR(pa);
}

/* the direct map of [pa, end), normal memory, in the largest blocks that fit */
static void
mapdirect(u64 pa, u64 end, int prot)
{
	u64 *e;
	int l;

	while(pa < end){
		if((pa & (LVLSIZE(2)-1)) == 0 && end - pa >= LVLSIZE(2))
			l = 2;
		else if((pa & (LVLSIZE(1)-1)) == 0 && end - pa >= LVLSIZE(1))
			l = 1;
		else
			l = 0;
		e = walk((uintptr)KADDR(pa), l, 1);
		if(e == nil)
			panic("mmuinit: no memory for the direct map");
		*e = pa | (pteflags(prot) & ~(l > 0 ? PTEtable : 0));
		pa += LVLSIZE(l);
	}
}

static void
mapimage(char *from, char *to, int prot)
{
	uintptr va;

	va = PGTRUNC(from);
	if(kmap(va, bootinfo->kpa + (va - (uintptr)text), PGROUND(to) - va, prot) < 0)
		panic("mmuinit: no memory to map the kernel");
}

static u64*
newtable(void)
{
	Page *p;

	p = pagealloc(0, Okernel);
	if(p == nil)
		panic("mmuinit: no memory");
	memset(pageva(p), 0, PGSIZE);
	return pageva(p);
}

void
mmuinit(void)
{
	Memrange *r, *last;
	u64 base, lim, fb, pa;
	int ips;

	if(bootinfo->kpa == 0)
		panic("mmuinit: the loader didn't say where the kernel is");
	print("torch: mmu: the loader's mair %#llx tcr %#llx sctlr %#llx\n", sysrd(mair_el1), sysrd(tcr_el1), sysrd(sctlr_el1));

	uroot0 = newtable();
	/*
	 * ttbrswitch's pages at their physical addresses, for mmucpuinit;
	 * the page before too, which UBSan's check of an indirect call reads.
	 */
	idroot = newtable();
	for(pa = PGTRUNC(imagepa(ttbrswitch)) - PGSIZE; pa < PGTRUNC(imagepa(ttbrswitch)) + 2*PGSIZE; pa += PGSIZE){
		u64 *e;

		if((e = walkpt(idroot, pa, 0, 1, nil)) == nil)
			panic("mmuinit: no memory");
		*e = pa | PTEvalid | PTEtable | PTEaf | PTEish | PTEattr(Anormal) | PTEro | PTEuxn;
	}
	root = newtable();

	last = bootinfo->mem + bootinfo->nmem;
	for(r = bootinfo->mem; r < last; r++){
		if(r->type == Mbad || r->type == Mfb || r->type == Mreserved)
			continue;
		base = PGTRUNC(r->base);
		lim = PGROUND(r->base + r->len);
		while(r+1 < last && r[1].type != Mbad && r[1].type != Mfb && r[1].type != Mreserved && PGTRUNC(r[1].base) <= lim){
			r++;
			if(PGROUND(r->base + r->len) > lim)
				lim = PGROUND(r->base + r->len);
		}
		mapdirect(base, lim, Mapwrite);
	}
	/* the framebuffer, uncached: the display reads it from memory */
	fb = bootinfo->fb.pa;
	if(bootinfo->fb.va != nil)
		mapdirect(PGTRUNC(fb), PGROUND(fb + (u64)bootinfo->fb.stride * bootinfo->fb.height), Mapwrite|Mapcombine);
	/* the device tree, wherever it is: if in memory already mapped, those pages are left as they are */
	for(pa = PGTRUNC(bootinfo->dtb); bootinfo->dtb != 0 && pa < bootinfo->dtb + dtbsize(); pa += PGSIZE)
		if(kmappa((uintptr)KADDR(pa)) == ~0UL)
			mapdirect(pa, pa + PGSIZE, 0);
	for(int i = 0; i < nearly; i++)
		for(pa = PGTRUNC(early[i].pa); pa < early[i].pa + early[i].size; pa += PGSIZE)
			*walk((uintptr)KADDR(pa), 0, 1) = pa | pteflags(Mapwrite|Mapuncached);

	mapimage(text, etext, Mapexec);
	mapimage((char*)PGROUND(etext), erodata, 0);
	mapimage((char*)PGROUND(erodata), end, Mapwrite);
	mapimage((char*)PGROUND(end), esyms, 0);

	if(walk(VMAP, 2, 1) == nil)
		panic("mmuinit: no memory for the vmap region's tables");
	frozen = 1;

	/*
	 * TCR_EL1 (ARM ARM D17.2.131): 48 bits each side (T0SZ, T1SZ 16),
	 * 4 KB granules, tables walked write-back and inner shareable, the
	 * physical address size the CPU has (ID_AA64MMFR0_EL1.PARange, at
	 * most 48 bits), 8-bit ASIDs taken from TTBR0.
	 */
	ips = sysrd(id_aa64mmfr0_el1) & 0xf;
	if(ips > 5)
		ips = 5;
	tcr = 16 | 1<<8 | 1<<10 | 3<<12 | 0<<14 |
		16<<16 | 1<<24 | 1<<26 | 3<<28 | 2ULL<<30 |
		(u64)ips<<32;
	mmucpuinit();
	print("torch: mmu 1 GB pages in the direct map, %d-bit physical addresses\n", (int[]){32, 36, 40, 42, 44, 48}[ips]);
}


/*
 * This CPU on the kernel's tables; no print: it may be on the loader's
 * stack. ttbrswitch is called at its physical address (entry.S says why),
 * which idroot maps in TTBR0's half; it stays there until the CPU is on
 * a stack of ours (loaderdone). Whatever the loader's TTBR0 had cached goes
 * first: it may map the same address differently.
 */
void
mmucpuinit(void)
{
	void (*f)(u64, u64, u64, u64);

	syswr(ttbr0_el1, PADDR(idroot));
	isb();
	__asm__ volatile("tlbi vmalle1" : : : "memory");
	dsb(nsh);
	isb();
	f = (void(*)(u64, u64, u64, u64))imagepa(ttbrswitch);
	f(MAIR, tcr, PADDR(root), SCTLR);
	/* the user may read the virtual counter (CNTKCTL_EL1.EL0VCTEN) */
	syswr(cntkctl_el1, sysrd(cntkctl_el1) | 1<<1);
}

/*
 * From archstack, on a stack of ours: the loader's identity map in TTBR0
 * goes. Its entries are global, which TLBI ASIDE1 wouldn't forget, and at
 * addresses a process may use: so everything this CPU cached goes too.
 */
void
loaderdone(void)
{
	syswr(ttbr0_el1, PADDR(uroot0));
	isb();
	__asm__ volatile("tlbi vmalle1" : : : "memory");
	dsb(nsh);
	isb();
}

/* what this CPU cached of the user's mappings, gone (they're all ASID 0, not global) */
static void
userforget(void)
{
	dsb(ishst);
	__asm__ volatile("tlbi aside1, xzr" : : : "memory");
	dsb(nsh);
	isb();
}

static void
setuser(u64 *t)
{
	syswr(ttbr0_el1, PADDR(t));
	isb();
	userforget();
}

static void freetables(Proc*);

void
mmuswitch(Proc *p)
{
	if(p == nil){
		if((sysrd(ttbr0_el1) & PTEaddr) != PADDR(uroot0))
			setuser(uroot0);
		return;
	}
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if(p->newtlb){
		p->newtlb = 0;
		if(p->mmuroot != nil){
			memset(pageva(p->mmuroot), 0, PGSIZE);
			freetables(p);
		}
	}
	setuser(p->mmuroot != nil ? pageva(p->mmuroot) : uroot0);
	m->kstack = (uintptr)p->kstack;
}

/* new instructions in a page: the instruction caches mustn't hold what was there before (ARM ARM D7.5.2) */
static void
syncicache(void *va, usize n)
{
	u64 ctr;
	uintptr a, dline, iline;

	ctr = sysrd(ctr_el0);
	dline = 4 << (ctr >> 16 & 0xf);
	iline = 4 << (ctr & 0xf);
	if(!(ctr & 1ULL<<28))		/* IDC: no need to clean to the point of unification */
		for(a = (uintptr)va & ~(dline-1); a < (uintptr)va + n; a += dline)
			__asm__ volatile("dc cvau, %0" : : "r"(a) : "memory");
	dsb(ish);
	if(ctr & 1ULL<<29)		/* DIC: no need to invalidate the instruction cache */
		;
	else if((ctr >> 14 & 3) != 3)	/* L1Ip: not PIPT, so the user's alias may hold lines this one wouldn't reach */
		__asm__ volatile("ic ialluis" : : : "memory");
	else
		for(a = (uintptr)va & ~(iline-1); a < (uintptr)va + n; a += iline)
			__asm__ volatile("ic ivau, %0" : : "r"(a) : "memory");
	dsb(ish);
	isb();
}

int
putmmu(uintptr va, uintptr pa, int prot)
{
	u64 *e, f;
	Page *r;

	if(va >= USTKTOP)
		panic("putmmu: %#lx is not a user address", va);
	if(up->mmuroot == nil){
		r = pagealloc(0, Ouser);
		if(r == nil)
			return -1;
		memset(pageva(r), 0, PGSIZE);
		up->mmuroot = r;
		setuser(pageva(r));
	}
	e = walkpt(pageva(up->mmuroot), va, 0, 1, &up->mmutables);
	if(e == nil)
		return -1;
	if(prot & Mapexec)
		syncicache(KADDR(pa), PGSIZE);
	f = PTEvalid | PTEtable | PTEaf | PTEng | PTEuser | PTEpxn | PTEish;
	if(!(prot & Mapwrite))
		f |= PTEro;
	if(!(prot & Mapexec))
		f |= PTEuxn;
	f |= PTEattr(prot & Mapcombine ? Anc : Anormal);
	if((*e & PTEvalid) && (*e & PTEaddr) != pa){
		/* another page where one was (copy-on-write): break before make (ARM ARM D8.14) */
		*e = 0;
		dsb(ishst);
		__asm__ volatile("tlbi vale1, %0" : : "r"((va >> PGSHIFT) & ((1ULL<<44)-1)) : "memory");
		dsb(nsh);
	}
	*e = pa | f;
	dsb(ishst);
	__asm__ volatile("tlbi vale1, %0" : : "r"((va >> PGSHIFT) & ((1ULL<<44)-1)) : "memory");
	dsb(nsh);
	isb();
	return 0;
}

static void
freetables(Proc *p)
{
	Page *t;

	while((t = p->mmutables) != nil){
		p->mmutables = t->next;
		pagefree(t);
	}
}

/*
 * Another CPU has changed something this one may have mapped (tlbshoot),
 * as x86-64's: the process's tables are cut off at the root if it shares
 * the segment, and everything cached is forgotten.
 */
void
mmushot(void)
{
	if(up != nil && up->newtlb && up->mmuroot != nil)
		memset(pageva(up->mmuroot), 0, PGSIZE);
	dsb(ishst);
	__asm__ volatile("tlbi vmalle1" : : : "memory");
	dsb(nsh);
	isb();
}

void
flushmmu(void)
{
	up->newtlb = 0;
	if(up->mmuroot == nil)
		return;
	memset(pageva(up->mmuroot), 0, PGSIZE);
	userforget();
	freetables(up);
}

void
mmurelease(Proc *p)
{
	Page *r;

	if(p == up)
		setuser(uroot0);
	freetables(p);
	r = p->mmuroot;
	p->mmuroot = nil;
	pagefree(r);
}
