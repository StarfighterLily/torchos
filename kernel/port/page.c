#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * Physical memory: a buddy allocator over the usable ranges of the memory
 * map (docs/kernel.md, "Physical memory").
 *
 * A block is 1<<order pages, starting at a frame number that is a multiple
 * of its size. Its buddy is the block of the same size beside it, the two
 * making one block of the next order: freeing a block whose buddy is free
 * joins them, and allocating from a larger block splits it.
 *
 * Only a block's first Page says anything about the block: its order, and
 * through owner whether it's free. Every other page in a block has order
 * Nohead, so a page in the middle of something is never mistaken for a
 * free buddy.
 *
 * One lock around it all, taken with interrupts off so a handler may
 * allocate. In front of it each CPU has a cache of single pages (m->pcache,
 * with a lock only so that another CPU may empty it when memory is short),
 * filled and emptied half a cache at a time, so that most pages are had
 * and given back without the CPUs meeting.
 */

Page *pages;
usize npage;
uintptr kmesgpa;

static Page freelist[Maxorder+1];	/* list heads: next and prev only */
static usize nfreeorder[Maxorder+1];
static usize nfree, ntotal;
static Lock pagelock;

/*
 * Commit (docs/kernel.md, "Commit"): every frame user memory, a kernel
 * stack or a pipe might come to need is counted when it's promised, and
 * the count never passes the limit, so a copy-on-write fault always finds
 * a frame. What isn't counted (the kernel's own heap and tables) comes out
 * of the floor kept back from the limit. The image cache's pages are
 * counted too, while it keeps them; it drops images no process is running
 * when a commit would fail without their frames.
 */
enum {
	Commitfloor	= (256*MB) >> PGSHIFT,	/* the most kept back for the kernel; else an eighth */
};
static usize commitlimit, ncommitted;
static Lock commitlock;

static void
listadd(int order, Page *p)
{
	Page *h;

	h = &freelist[order];
	p->next = h->next;
	p->prev = h;
	h->next->prev = p;
	h->next = p;
	p->owner = Ofree;
	p->order = order;
	nfreeorder[order]++;
}

static void
listdel(Page *p)
{
	p->prev->next = p->next;
	p->next->prev = p->prev;
	p->next = p->prev = nil;
	nfreeorder[p->order]--;
}

/* hand the allocator the frames [pfn, end), as the largest blocks that fit */
static void
addrange(usize pfn, usize end)
{
	int order;

	while(pfn < end){
		for(order = Maxorder; order > 0; order--)
			if((pfn & ((1UL<<order)-1)) == 0 && pfn + (1UL<<order) <= end)
				break;
		listadd(order, &pages[pfn]);
		nfree += 1UL<<order;
		pfn += 1UL<<order;
	}
}

static int
isram(int type)
{
	return type == Musable || type == Mloader || type == Mkernel || type == Macpireclaim;
}

/* the part of a usable range the kernel may use: whole pages, above archlowmem */
static u64
rbase(Memrange *r)
{
	u64 base;

	base = PGROUND(r->base);
	return base < archlowmem ? archlowmem : base;
}

static u64
rlen(Memrange *r)
{
	u64 base, lim;

	base = rbase(r);
	lim = PGTRUNC(r->base + r->len);
	return r->type == Musable && lim > base ? lim - base : 0;
}

/*
 * Two things come off the front of usable ranges before there is an
 * allocator to ask.
 *
 * kmesg's memory (cons.c, lastlog) is the start of the first range with
 * room: the lowest memory the kernel may use, which is the same address on
 * every boot of a machine whatever the kernel's size, as it must be for
 * the next boot to find this one's log.
 *
 * The Page array is the start of the largest range. It has an entry for
 * every frame up to the top of RAM, holes too, so finding a frame's Page
 * is an index.
 */
void
pageinit(void)
{
	Memrange *r, *big, *log;
	u64 top, base, lim;
	usize size, floor;

	top = 0;
	big = log = nil;
	for(r = bootinfo->mem; r < bootinfo->mem + bootinfo->nmem; r++){
		if(isram(r->type) && r->base + r->len > top)
			top = r->base + r->len;
		if(log == nil && rlen(r) >= Kmesgspace)
			log = r;
		if(big == nil || rlen(r) > rlen(big))
			big = r;
	}
	if(log != nil)
		kmesgpa = rbase(log);
	npage = top >> PGSHIFT;
	size = PGROUND(npage * sizeof(Page));
	if(big == nil || rlen(big) < size + Kmesgspace + PGSIZE)
		panic("no room for the page array: %lu bytes", size);
	pages = KADDR(rbase(big) + (big == log ? Kmesgspace : 0));
	memset(pages, 0, size);
	for(usize i = 0; i < npage; i++)
		pages[i].order = Nohead;
	for(int i = 0; i <= Maxorder; i++)
		freelist[i].next = freelist[i].prev = &freelist[i];

	for(r = bootinfo->mem; r < bootinfo->mem + bootinfo->nmem; r++){
		if(r->type != Musable)
			continue;
		base = rbase(r);
		lim = PGTRUNC(r->base + r->len);
		if(r == log)
			base += Kmesgspace;
		if(r == big)
			base += size;
		if(base < lim)
			addrange(base >> PGSHIFT, lim >> PGSHIFT);
	}
	ntotal = nfree;
	floor = ntotal / 8;
	if(floor > Commitfloor)
		floor = Commitfloor;
	commitlimit = ntotal - floor;
	print("torch: pages %lu free of %lu, page array %lu KB, commit limit %lu\n", nfree, npage, size >> 10, commitlimit);
}

/* p, a free block of order o, as one of a smaller order; pagelock is held */
static Page*
takeblock(Page *p, int o, int order)
{
	Page *b;

	listdel(p);
	/* split: keep the lower half each time, free the upper */
	while(o > order){
		o--;
		b = p + (1UL<<o);
		listadd(o, b);
	}
	p->order = order;
	p->owner = Ocached;	/* before the lock's let go: a free one could be joined to its buddy by another CPU */
	nfree -= 1UL<<order;
	return p;
}

/* a block from the free lists; pagelock is held */
static Page*
getblock(int order)
{
	int o;

	for(o = order; o <= Maxorder; o++)
		if(freelist[o].next != &freelist[o])
			return takeblock(freelist[o].next, o, order);
	return nil;
}

/* one whose addresses are below 4 GB */
static Page*
getlow(int order)
{
	Page *p;
	int o;

	for(o = order; o <= Maxorder; o++)
		for(p = freelist[o].next; p != &freelist[o]; p = p->next)
			if((usize)(p - pages) < 4*GB/PGSIZE)
				return takeblock(p, o, order);
	return nil;
}

/* and back; pagelock is held */
static void
putblock(Page *p)
{
	Page *b;
	usize pfn, bpfn;
	int order;

	order = p->order;
	pfn = p - pages;
	nfree += 1UL<<order;
	p->ref = 0;
	while(order < Maxorder){
		bpfn = pfn ^ (1UL<<order);
		if(bpfn >= npage)
			break;
		b = &pages[bpfn];
		if(b->owner != Ofree || b->order != order)
			break;
		listdel(b);
		/* the joined block starts at the lower of the two; the other is no longer a head */
		if(bpfn < pfn){
			pages[pfn].order = Nohead;
			pages[pfn].owner = Onone;
			pfn = bpfn;
		}else{
			b->order = Nohead;
			b->owner = Onone;
		}
		order++;
	}
	listadd(order, &pages[pfn]);
}

enum {
	Npcache	= 64,		/* pages in a CPU's cache */
};

/* a page from this CPU's cache, half filled first if it's empty */
static Page*
cachealloc(void)
{
	Mach *mp;
	Page *p;

	mp = m;
	ilock(&mp->pcl);
	if(mp->npcache == 0){
		ilock(&pagelock);
		while(mp->npcache < Npcache/2 && (p = getblock(0)) != nil){
			p->next = mp->pcache;
			mp->pcache = p;
			mp->npcache++;
		}
		iunlock(&pagelock);
	}
	p = mp->pcache;
	if(p != nil){
		mp->pcache = p->next;
		p->next = nil;
		mp->npcache--;
	}
	iunlock(&mp->pcl);
	return p;
}

/* all but n of a CPU's cached pages to the free lists; its pcl is held */
static void
cacheempty(Mach *mp, int n)
{
	Page *p;

	ilock(&pagelock);
	while(mp->npcache > n){
		p = mp->pcache;
		mp->pcache = p->next;
		mp->npcache--;
		putblock(p);
	}
	iunlock(&pagelock);
}

static void
cachefree(Page *p)
{
	Mach *mp;

	mp = m;
	ilock(&mp->pcl);
	if(mp->npcache >= Npcache)
		cacheempty(mp, Npcache/2);
	p->owner = Ocached;
	p->next = mp->pcache;
	mp->pcache = p;
	mp->npcache++;
	iunlock(&mp->pcl);
}

void
pagedrain(void)
{
	for(int i = 0; i < ncpu; i++){
		ilock(&machs[i]->pcl);
		cacheempty(machs[i], 0);
		iunlock(&machs[i]->pcl);
	}
}

static Page*
allocated(Page *p, int owner)
{
	p->owner = owner;
	p->ref = 1;
	p->free = nil;
	p->class = 0;
	return p;
}

Page*
pagealloc(int order, int owner)
{
	Page *p;

	if(order < 0 || order > Maxorder)
		return nil;
	p = nil;
	if(order == 0)
		p = cachealloc();
	if(p == nil){
		ilock(&pagelock);
		p = getblock(order);
		iunlock(&pagelock);
	}
	if(p == nil){
		/* the other CPUs' caches may have it, or the halves of it */
		pagedrain();
		ilock(&pagelock);
		p = getblock(order);
		iunlock(&pagelock);
	}
	return p == nil ? nil : allocated(p, owner);
}

/* for a device that can't be told of addresses past 4 GB */
Page*
pagealloclow(int order, int owner)
{
	Page *p;

	if(order < 0 || order > Maxorder)
		return nil;
	ilock(&pagelock);
	p = getlow(order);
	iunlock(&pagelock);
	if(p == nil){
		pagedrain();
		ilock(&pagelock);
		p = getlow(order);
		iunlock(&pagelock);
	}
	return p == nil ? nil : allocated(p, owner);
}

void
pagefree(Page *p)
{
	if(p == nil)
		return;
	if(p < pages || p >= pages + npage || p->owner == Ofree || p->owner == Ocached || p->owner == Onone || p->order > Maxorder)
		panic("pagefree: not an allocated page: frame %ld owner %d order %d", (long)(p - pages), p->owner, p->order);
	if(p->order == 0){
		p->ref = 0;
		cachefree(p);
		return;
	}
	ilock(&pagelock);
	putblock(p);
	iunlock(&pagelock);
}

/* user pages are shared copy-on-write: the last reference frees it */
void
putpage(Page *p)
{
	if(__atomic_sub_fetch(&p->ref, 1, __ATOMIC_ACQ_REL) == 0)
		pagefree(p);
}

/* n more frames promised if there are that many unpromised, or -1 */
int
commitfree(usize n)
{
	ilock(&commitlock);
	if(n <= commitlimit - ncommitted){
		ncommitted += n;
		iunlock(&commitlock);
		return 0;
	}
	iunlock(&commitlock);
	return -1;
}

/*
 * n more frames promised, or -1. If that's needed, the caches give back
 * what they hold and nobody is using: the block cache its clean blocks
 * first (a block is one read to have again), then the image cache the
 * programs nobody runs. But not if even all of that wouldn't be enough,
 * so a request that must fail doesn't empty the caches.
 */
int
commit(usize n)
{
	usize npages, nunused, nidle, avail, nb, nd;

	for(;;){
		if(commitfree(n) == 0)
			return 0;
		imagestat(&npages, &nunused);
		nidle = bcachestat(&nb, &nd);
		ilock(&commitlock);
		avail = commitlimit - ncommitted;
		iunlock(&commitlock);
		if(n <= avail)
			continue;	/* given back meanwhile */
		if(n > avail + nunused + nidle)
			return -1;
		if(bcachereclaim(n - avail) > 0)
			continue;
		if(!imagereclaim())
			return -1;
	}
}

void
uncommit(usize n)
{
	ilock(&commitlock);
	if(n > ncommitted)
		panic("uncommit: %lu of %lu", n, ncommitted);
	ncommitted -= n;
	iunlock(&commitlock);
}

usize
committed(usize *limit)
{
	if(limit != nil)
		*limit = commitlimit;
	return ncommitted;
}

usize
pagesfree(void)
{
	usize n;

	n = nfree;
	for(int i = 0; i < ncpu; i++)
		n += machs[i]->npcache;
	return n;
}

usize
pagestotal(void)
{
	return ntotal;
}

usize
pagesfreeorder(int order)
{
	return nfreeorder[order];
}
