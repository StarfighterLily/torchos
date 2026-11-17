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
 * neighbours, and is used again first.
 */

typedef struct Vfree Vfree;
struct Vfree {
	uintptr	va;
	usize	size;
	Vfree	*next;
};

static Vfree *vfree;
static uintptr vnext = VMAP;
static Lock vlock;	/* vfree and vnext. The page tables need none while the kernel runs on one CPU at a time (D8) */

static void vafree1(uintptr, usize);

static uintptr
vaalloc(usize size)
{
	Vfree *f, **l;
	uintptr va;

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
	vafree1(va, size);
	iunlock(&vlock);
}

static void
vafree1(uintptr va, usize size)
{
	Vfree *f, *n, **l;

	for(l = &vfree; (f = *l) != nil && f->va + f->size < va; l = &f->next)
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

void*
vmap(uintptr pa, usize size)
{
	uintptr va, off;

	off = pa & (PGSIZE-1);
	if(size == 0 || size > VMAPSIZE)
		return nil;
	size = PGROUND(size + off);
	va = vaalloc(size);
	if(va == 0)
		return nil;
	if(kmap(va, pa - off, size, Mapwrite|Mapuncached) < 0){
		vafree(va, size);
		return nil;
	}
	return (void*)(va + off);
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
