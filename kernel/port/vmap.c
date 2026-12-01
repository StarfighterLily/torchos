#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * The vmap region (docs/kernel.md, "Physical memory"): kernel virtual
 * addresses for what must be contiguous there but needn't be in physical
 * memory. Kernel stacks, each with an unmapped guard page below it so an
 * overflow faults instead of writing on a neighbour; and device memory.
 *
 * Addresses are handed out from the bottom of the region upward. What is
 * given back goes on a list, sorted by address and joined with its
 * neighbours, and is used again first. But with several CPUs, not before
 * every CPU has flushed its TLB, which may still hold what was mapped
 * there: until then nothing uses the addresses, so it does no harm. They
 * wait in a second list, and are all made good at once when there are
 * enough of them.
 */

typedef struct Vfree Vfree;
struct Vfree {
	uintptr	va;
	usize	size;
	Vfree	*next;
};

enum {
	Maxstale = 4*MB,	/* that many bytes of addresses wait for a flush; or any, when there's nothing else */
};

static Vfree *vfree;
static Vfree *vstale;		/* unmapped, but perhaps still in another CPU's TLB */
static usize nstale;
static uintptr vnext = VMAP;
static Lock vlock;	/* vfree, vstale and vnext; the page tables have their own */

static void vafree1(Vfree**, uintptr, usize);

/* the stale addresses made good: flushed from every CPU's TLB */
void
vmapflush(void)
{
	Vfree *f, *next;

	ilock(&vlock);
	f = vstale;
	vstale = nil;
	nstale = 0;
	iunlock(&vlock);
	if(f == nil)
		return;
	tlbshoot(onlinecpus);
	ilock(&vlock);
	for(; f != nil; f = next){
		next = f->next;
		vafree1(&vfree, f->va, f->size);
		free(f);
	}
	iunlock(&vlock);
}

static uintptr
vaalloc(usize size)
{
	Vfree *f, **l;
	uintptr va;

	if(nstale > Maxstale || (nstale > 0 && size > VMAP + VMAPSIZE - vnext))
		vmapflush();
	ilock(&vlock);
	for(l = &vfree; (f = *l) != nil; l = &f->next){
		if(f->size < size)
			continue;
		va = f->va;
		f->va += size;
		f->size -= size;
		if(f->size == 0){
			*l = f->next;
			free(f);
		}
		iunlock(&vlock);
		return va;
	}
	va = 0;
	if(size <= VMAP + VMAPSIZE - vnext){
		va = vnext;
		vnext += size;
	}
	iunlock(&vlock);
	return va;
}

static void
vafree(uintptr va, usize size)
{
	ilock(&vlock);
	if(ncpu <= 1)
		vafree1(&vfree, va, size);
	else{
		vafree1(&vstale, va, size);
		nstale += size;
	}
	iunlock(&vlock);
}

/* into a list, sorted and joined */
static void
vafree1(Vfree **list, uintptr va, usize size)
{
	Vfree *f, *n, **l;

	for(l = list; (f = *l) != nil && f->va + f->size < va; l = &f->next)
		;
	if(f != nil && f->va + f->size == va){
		f->size += size;
		n = f->next;
		if(n != nil && f->va + f->size == n->va){
			f->size += n->size;
			f->next = n->next;
			free(n);
		}
		return;
	}
	if(f != nil && va + size == f->va){
		f->va = va;
		f->size += size;
		return;
	}
	n = malloc(sizeof *n);
	if(n == nil)
		return;		/* no memory to remember it with: the addresses are lost, the region is vast */
	n->va = va;
	n->size = size;
	n->next = f;
	*l = n;
}

static void*
vmapprot(uintptr pa, usize size, int prot)
{
	uintptr va, off;

	off = pa & (PGSIZE-1);
	if(size == 0 || size > VMAPSIZE)
		return nil;
	size = PGROUND(size + off);
	va = vaalloc(size);
	if(va == 0)
		return nil;
	if(kmap(va, pa - off, size, Mapwrite|prot) < 0){
		vafree(va, size);
		return nil;
	}
	return (void*)(va + off);
}

void*
vmap(uintptr pa, usize size)
{
	return vmapprot(pa, size, Mapuncached);
}

/* for a framebuffer: written much, read little */
void*
vmapcombine(uintptr pa, usize size)
{
	return vmapprot(pa, size, Mapcombine);
}

void
vunmap(void *v, usize size)
{
	uintptr va;

	va = PGTRUNC(v);
	size = PGROUND(size + ((uintptr)v - va));
	kunmap(va, size);
	vafree(va, size);
}

/* undo a stack of which the first `mapped` bytes above the guard page have pages */
static void
stackunmap(uintptr va, usize mapped)
{
	for(uintptr a = va; a < va + mapped; a += PGSIZE)
		pagefree(papage(kmappa(a)));
	kunmap(va, mapped);
	vafree(va - PGSIZE, PGSIZE + Kstack);
}

/*
 * A stack's pages needn't be neighbours in physical memory, so they are
 * allocated one at a time: a stack can be had as long as any pages are free.
 */
void*
stackalloc(void)
{
	Page *p;
	uintptr va, a;

	va = vaalloc(PGSIZE + Kstack);
	if(va == 0)
		return nil;
	va += PGSIZE;		/* the guard page stays unmapped */
	for(a = va; a < va + Kstack; a += PGSIZE){
		p = pagealloc(0, Okernel);
		if(p == nil || kmap(a, pagepa(p), PGSIZE, Mapwrite) < 0){
			pagefree(p);
			stackunmap(va, a - va);
			return nil;
		}
	}
	return (void*)(va + Kstack);
}

void
stackfree(void *top)
{
	if(top != nil)
		stackunmap((uintptr)top - Kstack, Kstack);
}
