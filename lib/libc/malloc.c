#include <u.h>
#include <libc.h>

/*
 * malloc: a first-fit allocator over one arena grown with brk, Plan 9's
 * in shape (docs/userland.md, "Libraries"). Blocks are free or in use,
 * and free() coalesces a block with its neighbours. The arena starts at
 * the end of BSS, where brk begins.
 */

union Hdr {
	struct {
		union Hdr *next;
		usize	n;	/* the block's size, in union Hdr units */
	} s;
	u64	align;
};

static union Hdr base;
static union Hdr *freep;
static void *curbrk;

extern char end[];

#define NALLOC 1024	/* header units from the system at once */

static void *
sbrkup(usize nb)
{
	char *old, *top;

	if(curbrk == nil)
		curbrk = (void*)((((uintptr)end) + 4095) & ~4095UL);
	old = curbrk;
	top = (char*)curbrk + nb;
	if(((uintptr)top & 4095) != 0)
		top = (char*)(((uintptr)top + 4095) & ~4095UL);
	if(top <= (char*)old)
		return (void*)-1;
	if(brk(top) < 0)
		return (void*)-1;
	curbrk = top;
	return old;
}

static union Hdr *
morecore(usize nu)
{
	union Hdr *up;
	usize n;

	if(nu < NALLOC)
		nu = NALLOC;
	n = nu * sizeof(union Hdr);
	up = sbrkup(n);
	if(up == (void*)-1)
		return nil;
	up->s.n = nu;
	free(up + 1);
	return freep;
}

void *
malloc(usize nbytes)
{
	union Hdr *p, *prev;
	usize nunits;

	nunits = (nbytes + sizeof(union Hdr) - 1) / sizeof(union Hdr) + 1;
	if((p = freep) == nil){
		base.s.next = &base;
		base.s.n = 0;
		freep = p = &base;
	}
	for(prev = p, p = p->s.next;; prev = p, p = p->s.next){
		if(p->s.n >= nunits){
			if(p->s.n == nunits)
				prev->s.next = p->s.next;
			else{
				p->s.n -= nunits;
				p += p->s.n;
				p->s.n = nunits;
			}
			freep = prev;
			return p + 1;
		}
		if(p == freep){
			p = morecore(nunits);
			if(p == nil)
				return nil;
		}
	}
}

void
free(void *ap)
{
	union Hdr *bp, *p;

	if(ap == nil)
		return;
	bp = (union Hdr*)ap - 1;
	for(p = freep; !(bp > p && bp < p->s.next); p = p->s.next)
		if(p >= p->s.next && (bp > p || bp < p->s.next))
			break;
	if(bp + bp->s.n == p->s.next){
		bp->s.n += p->s.next->s.n;
		bp->s.next = p->s.next->s.next;
	}else
		bp->s.next = p->s.next;
	if(p + p->s.n == bp){
		p->s.n += bp->s.n;
		p->s.next = bp->s.next;
	}else
		p->s.next = bp;
	freep = bp;
}