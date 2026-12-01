#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

/*
 * The kernel's page tables.
 *
 * Four levels of 512 entries, each level indexed by nine more bits of the
 * address, the last by bits 12 to 20 (Intel SDM volume 3, chapter 4,
 * "4-level paging"). An entry at the second or third level with PS set maps
 * 2 MB or 1 GB itself instead of pointing at a lower table.
 *
 * mmuinit builds the kernel's half from nothing and leaves the boot
 * loader's tables behind:
 *	KZERO	every range in the memory map, read+write, in the largest
 *		pages that fit (the image's frames too: its text is
 *		read-only at its link address, not through this alias);
 *	the image at its link address, 4 KB pages: text read+execute,
 *		read-only data and the symbol table read, data read+write;
 *	VMAP	empty: vmap.c fills it through kmap.
 * Nothing but text can be executed, where the CPU can say so (NX).
 *
 * Tables for the kernel's half are never freed. Each process's top level
 * copies the kernel's upper half and so shares every table below it; for
 * that to stay true the kernel's top level must gain no entries once
 * processes exist, so mmuinit makes the one the vmap region needs, and
 * walk refuses to add another.
 *
 * The user's half of a process's tables is only a cache of its segments
 * (docs/kernel.md, "Segments"): putmmu adds a page as a fault finds it;
 * flushmmu throws the lot away and they are found again.
 */

enum {
	/* page-table entry bits (SDM vol. 3, table 4-20) */
	PTEP	= 1<<0,		/* present */
	PTEW	= 1<<1,		/* writable */
	PTEU	= 1<<2,		/* user mode may use it */
	PTEPWT	= 1<<3,		/* with PCD, picks the memory type: PCD alone is uncached, PWT alone (mmucpuinit's PAT) write-combining */
	PTEPCD	= 1<<4,
	PTEPS	= 1<<7,		/* this entry maps a large page */

	Efer	= 0xc0000080,	/* the MSR with long mode's switches (SDM vol. 4) */
	Patmsr	= 0x277,	/* the page attribute table (SDM vol. 3, 12.12): eight memory types, a byte each; the index is PAT, PCD and PWT */
	Efernxe	= 1<<11,	/* honour PTENX */
	Cr0wp	= 1<<16,	/* read-only pages are read-only to the kernel too */
	Cr4smap	= 1<<21,	/* the kernel may not touch user pages: off, since system calls do */
	Cr4smep	= 1<<20,	/* the kernel may not run user pages: on where the CPU has it */
	Cpuidext7 = 7,		/* structured extended features, in ebx: */
	Ext7smep = 1<<7,

	Nkernel	= 256,		/* pml4 entries 256 to 511 are the kernel's half */

	Cpuidext = 0x80000001,	/* extended features, in edx: */
	Extnx	= 1<<20,
	Ext1gb	= 1<<26,
};

#define PATTYPES 0x0007040600070106ULL	/* as it is at reset, but index 1 (PWT) is write-combining, not write-through */
#define PTENX	(1ULL<<63)			/* not executable */
#define PTEADDR	0x000ffffffffff000ULL		/* the frame, or the next table */
#define LVLSIZE(l)	(PGSIZE << (9*(l)))	/* what an entry at level l maps: 4 KB, 2 MB, 1 GB */

static u64 *pml4;
static u64 nx;		/* PTENX if this CPU has it */
static int gbpages;
static int frozen;	/* processes share the kernel's top level: it may not grow */
static Lock kmaplock;	/* the kernel's tables below that, as kmap and kunmap change them */

/*
 * The entry for va at a level (0: a 4 KB page) in the tables under root,
 * making tables on the way if asked, with flags tf, chained on *list if
 * there's one; nil if it can't be reached.
 */
static u64*
walkpt(u64 *root, uintptr va, int level, int alloc, u64 tf, Page **list)
{
	u64 *t, *e;
	Page *p;

	t = root;
	for(int l = 3;; l--){
		e = &t[(va >> (PGSHIFT + 9*l)) & 0x1ff];
		if(l == level)
			return e;
		if(!(*e & PTEP)){
			if(!alloc)
				return nil;
			if(l == 3 && root == pml4 && frozen)
				panic("mmu: a new top-level entry for %#lx after processes began", va);
			if((p = pagealloc(0, list != nil ? Ouser : Okernel)) == nil)
				return nil;
			memset(pageva(p), 0, PGSIZE);
			if(list != nil){
				p->next = *list;
				*list = p;
			}
			*e = pagepa(p) | tf;
		}else if(*e & PTEPS)
			return nil;
		t = KADDR(*e & PTEADDR);
	}
}

static u64*
walk(uintptr va, int level, int alloc)
{
	return walkpt(pml4, va, level, alloc, PTEP|PTEW, nil);
}

static u64
pteflags(int prot)
{
	u64 f;

	f = PTEP;
	if(prot & Mapwrite)
		f |= PTEW;
	if(!(prot & Mapexec))
		f |= nx;
	if(prot & Mapuncached)
		f |= PTEPCD;
	if(prot & Mapcombine)
		f |= PTEPWT;
	return f;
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
		invlpg(a);
	}
}

/* from the tables, and this CPU's TLB: vmap.c sees to the others' */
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
		invlpg(va + off);
	}
	iunlock(&kmaplock);
	return 0;
}

uintptr
kmappa(uintptr va)
{
	u64 *t, e;

	t = pml4;
	for(int l = 3;; l--){
		e = t[(va >> (PGSHIFT + 9*l)) & 0x1ff];
		if(!(e & PTEP))
			return ~0UL;
		if(l == 0 || (e & PTEPS))
			return (e & PTEADDR & ~(LVLSIZE(l)-1)) | (va & (LVLSIZE(l)-1));
		t = KADDR(e & PTEADDR);
	}
}

/* the direct map of [pa, end): large pages wherever the addresses and what's left allow */
static void
mapdirect(u64 pa, u64 end)
{
	u64 *e;
	int l;

	while(pa < end){
		if(gbpages && (pa & (LVLSIZE(2)-1)) == 0 && end - pa >= LVLSIZE(2))
			l = 2;
		else if((pa & (LVLSIZE(1)-1)) == 0 && end - pa >= LVLSIZE(1))
			l = 1;
		else
			l = 0;
		e = walk((uintptr)KADDR(pa), l, 1);
		if(e == nil)
			panic("mmuinit: no memory for the direct map");
		*e = pa | PTEP | PTEW | nx | (l > 0 ? PTEPS : 0);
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

void
mmuinit(void)
{
	Memrange *r, *last;
	u32 ax, bx, cx, dx;
	u64 base, lim, fb;
	Page *p;

	if(bootinfo->kpa == 0)
		panic("mmuinit: the loader didn't say where the kernel is");

	cpuid(Cpuidext, 0, &ax, &bx, &cx, &dx);
	if(dx & Extnx)
		nx = PTENX;
	gbpages = (dx & Ext1gb) != 0;

	p = pagealloc(0, Okernel);
	if(p == nil)
		panic("mmuinit: no memory");
	pml4 = pageva(p);
	memset(pml4, 0, PGSIZE);

	/* ranges that touch once rounded to pages are mapped as one, so large pages can span them */
	last = bootinfo->mem + bootinfo->nmem;
	for(r = bootinfo->mem; r < last; r++){
		if(r->type == Mbad)
			continue;
		base = PGTRUNC(r->base);
		lim = PGROUND(r->base + r->len);
		while(r+1 < last && r[1].type != Mbad && PGTRUNC(r[1].base) <= lim){
			r++;
			if(PGROUND(r->base + r->len) > lim)
				lim = PGROUND(r->base + r->len);
		}
		mapdirect(base, lim);
	}

	/* the console is about to print through this: don't count on the map having listed it */
	fb = bootinfo->fb.pa;
	if(bootinfo->fb.va != nil && kmappa((uintptr)KADDR(fb)) == ~0UL)
		mapdirect(PGTRUNC(fb), PGROUND(fb + (u64)bootinfo->fb.stride * bootinfo->fb.height));

	mapimage(text, etext, Mapexec);
	mapimage((char*)PGROUND(etext), erodata, 0);
	mapimage((char*)PGROUND(erodata), end, Mapwrite);
	mapimage((char*)PGROUND(end), esyms, 0);

	/* the vmap region's top-level entry, now, so every process's copy has it */
	if(walk(VMAP, 2, 1) == nil)
		panic("mmuinit: no memory for the vmap region's tables");
	frozen = 1;
	mmucpuinit();
	print("torch: mmu %s pages in the direct map%s\n", gbpages ? "1 GB" : "2 MB", nx ? "" : ", no NX");
}

/* this CPU on the kernel's tables, with the rules it's to apply to them; no print: it may be on the loader's stack */
void
mmucpuinit(void)
{
	u32 ax, bx, cx, dx;

	if(nx)
		wrmsr(Efer, rdmsr(Efer) | Efernxe);
	wrmsr(Patmsr, PATTYPES);	/* before putcr3: none of our mappings uses index 1 yet */
	putcr0(getcr0() | Cr0wp);
	putcr4(getcr4() & ~Cr4smap);
	cpuid(0, 0, &ax, &bx, &cx, &dx);
	if(ax >= Cpuidext7){
		cpuid(Cpuidext7, 0, &ax, &bx, &cx, &dx);
		if(bx & Ext7smep)
			putcr4(getcr4() | Cr4smep);
	}
	putcr3(PADDR(pml4));
}

/*
 * Processes' address spaces. A root is made at the first putmmu: the
 * kernel's upper half copied, the user's half empty.
 */
static int
mkroot(Proc *p)
{
	Page *r;
	u64 *t;

	r = pagealloc(0, Ouser);
	if(r == nil)
		return -1;
	t = pageva(r);
	memset(t, 0, PGSIZE/2);
	memmove(t + Nkernel, pml4 + Nkernel, PGSIZE/2);
	p->mmuroot = r;
	return 0;
}

static void freetables(Proc*);

/*
 * p->mach is set by now, and newtlb looked at after: procflushseg sets
 * newtlb and then looks at p->mach, so either it's seen here or this CPU
 * is asked to flush (tlbshoot).
 */
void
mmuswitch(Proc *p)
{
	if(p == nil){
		if(getcr3() != PADDR(pml4))
			putcr3(PADDR(pml4));
		return;
	}
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if(p->newtlb){
		/* a segment it shares changed while it was off the CPU (procflushseg) */
		p->newtlb = 0;
		if(p->mmuroot != nil){
			memset(pageva(p->mmuroot), 0, PGSIZE/2);
			freetables(p);
		}
	}
	if(p->mmuroot != nil)
		putcr3(pagepa(p->mmuroot));
	else if(getcr3() != PADDR(pml4))
		putcr3(PADDR(pml4));
	tssrsp0((uintptr)p->kstack);
	m->kstack = (uintptr)p->kstack;
}

int
putmmu(uintptr va, uintptr pa, int prot)
{
	u64 *e, f;

	if(va >= USTKTOP)
		panic("putmmu: %#lx is not a user address", va);
	if(up->mmuroot == nil){
		if(mkroot(up) < 0)
			return -1;
		putcr3(pagepa(up->mmuroot));
	}
	e = walkpt(pageva(up->mmuroot), va, 0, 1, PTEP|PTEW|PTEU, &up->mmutables);
	if(e == nil)
		return -1;
	f = PTEP | PTEU;
	if(prot & Mapwrite)
		f |= PTEW;
	if(!(prot & Mapexec))
		f |= nx;
	if(prot & Mapcombine)
		f |= PTEPWT;
	*e = pa | f;
	invlpg(va);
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
 * Another CPU has changed something this one may have mapped (tlbshoot):
 * at interrupt level, or spinning for a lock. The process's newtlb says if
 * it's a segment it shares: the tables are cut off here and freed when it
 * next runs, since it may be in putmmu.
 */
void
mmushot(void)
{
	if(up != nil && up->newtlb && up->mmuroot != nil)
		memset(pageva(up->mmuroot), 0, PGSIZE/2);
	putcr3(getcr3());
}

void
flushmmu(void)
{
	up->newtlb = 0;
	if(up->mmuroot == nil)
		return;
	memset(pageva(up->mmuroot), 0, PGSIZE/2);
	putcr3(pagepa(up->mmuroot));		/* every user translation forgotten */
	freetables(up);
}

void
mmurelease(Proc *p)
{
	Page *r;

	if(p == up)
		putcr3(PADDR(pml4));
	freetables(p);
	r = p->mmuroot;
	p->mmuroot = nil;	/* first: mmushot may come in between */
	pagefree(r);
}
