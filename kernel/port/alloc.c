#include "u.h"
#include "lib.h"
#include "port.h"

/*
 * The kernel heap (docs/kernel.md, "Physical memory").
 *
 * Eight sizes, 16 bytes to 2 KB, each cut from slabs of one page. A slab
 * keeps nothing in the page itself: its list of free objects, its count of
 * objects in use and its size class are in the page's Page. Anything larger
 * than 2 KB is a block from the page allocator, up to its largest (4 MB).
 *
 * A slab whose last object is freed goes straight back to the page
 * allocator, so the heap never holds memory it isn't using.
 *
 * malloc returns nil when there is no memory, and its callers must look.
 * smalloc (sleep until there is some) comes with processes, at N3.
 */

enum {
	Minshift = 4,		/* 16 bytes */
	Maxshift = 11,		/* 2 KB */
	Nclass	= Maxshift - Minshift + 1,

	/* Page.class */
	Cbig	= Nclass + 1,	/* a block from the page allocator, not a slab */
};

/* per class, the slabs with at least one object free */
static Page *partial[Nclass];
static Lock heaplock;		/* partial[] and every slab's free list; taken before page.c's lock */

static void
partialadd(int c, Page *p)
{
	p->prev = nil;
	p->next = partial[c];
	if(p->next != nil)
		p->next->prev = p;
	partial[c] = p;
}

static void
partialdel(int c, Page *p)
{
	if(p->prev != nil)
		p->prev->next = p->next;
	else
		partial[c] = p->next;
	if(p->next != nil)
		p->next->prev = p->prev;
	p->next = p->prev = nil;
}

static Page*
newslab(int c)
{
	Page *p;
	char *v;
	usize size;

	p = pagealloc(0, Okernel);
	if(p == nil)
		return nil;
	size = 1UL << (c + Minshift);
	v = pageva(p);
	/* thread every object onto the free list, the lowest first */
	for(usize off = PGSIZE; off >= size; off -= size){
		*(void**)(v + off - size) = p->free;
		p->free = v + off - size;
	}
	p->class = c + 1;
	p->ref = 0;
	partialadd(c, p);
	return p;
}

void*
malloc(usize n)
{
	Page *p;
	void *v;
	int c, order;

	if(n > 1UL<<Maxshift){
		for(order = 0; order <= Maxorder && (PGSIZE<<order) < n; order++)
			;
		p = pagealloc(order, Okernel);
		if(p == nil)
			return nil;
		p->class = Cbig;
		v = pageva(p);
		memset(v, 0, PGSIZE<<order);
		return v;
	}
	for(c = 0; (1UL << (c + Minshift)) < n; c++)
		;
	ilock(&heaplock);
	p = partial[c];
	if(p == nil && (p = newslab(c)) == nil){
		iunlock(&heaplock);
		return nil;
	}
	v = p->free;
	p->free = *(void**)v;
	p->ref++;
	if(p->free == nil)
		partialdel(c, p);
	iunlock(&heaplock);
	memset(v, 0, 1UL << (c + Minshift));
	return v;
}

void
free(void *v)
{
	Page *p;
	int c;

	if(v == nil)
		return;
	p = papage(PADDR(PGTRUNC(v)));
	if((uintptr)v < KZERO || p >= pages + npage || p->owner != Okernel || p->class == 0)
		panic("free: %p didn't come from malloc", v);
	if(p->class == Cbig){
		if(v != pageva(p))
			panic("free: %p is inside a block", v);
		p->class = 0;
		pagefree(p);
		return;
	}
	c = p->class - 1;
	if(((uintptr)v & ((1UL << (c + Minshift)) - 1)) != 0 || p->ref == 0)
		panic("free: %p is not an object of its slab", v);
	ilock(&heaplock);
	if(p->free == nil)
		partialadd(c, p);
	*(void**)v = p->free;
	p->free = v;
	if(--p->ref == 0){
		partialdel(c, p);
		p->class = 0;
		p->free = nil;
		pagefree(p);
	}
	iunlock(&heaplock);
}
