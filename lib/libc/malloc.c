#include <u.h>
#include <libc.h>

/*
 * malloc: a first-fit allocator over one arena grown with brk, Plan 9's
 * in shape (docs/userland.md, "Libraries"). Blocks are free or in use,
 * and free() coalesces a block with its neighbours. The arena starts at
 * the end of BSS, where brk begins.
 *
 * brk and sbrk are here, as Plan 9's are, so that the break malloc knows
 * is the break: a program that takes memory with sbrk takes it above the
 * arena, and malloc grows from wherever brk last left it.
 *
 * One lock for the arena: processes made with RFMEM share it, and the
 * break, which is the BSS segment's top for all of them.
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
static Lock arena;

static void	free1(void*);

extern char end[];

#define NALLOC 1024	/* header units from the system at once */

int	brk_(void*);

int
brk(void *p)
{
	if(brk_(p) < 0)
		return -1;
	curbrk = (void*)(((uintptr)p + 4095) & ~4095UL);	/* as the kernel rounds it */
	return 0;
}

void *
sbrk(usize nb)
{
	char *old, *top;

	if(curbrk == nil)
		curbrk = (void*)((((uintptr)end) + 4095) & ~4095UL);
	old = curbrk;
	top = (char*)curbrk + nb;
	if(((uintptr)top & 4095) != 0)
		top = (char*)(((uintptr)top + 4095) & ~4095UL);
	if(top < (char*)old){
		werrstr("out of memory");	/* as the kernel would say */
		return (void*)-1;
	}
	if(brk(top) < 0)
		return (void*)-1;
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
	up = sbrk(n);
	if(up == (void*)-1)
		return nil;
	/* all sbrk gave, to the page: what's past nu would be lost, and keep this block from joining the one below */
	up->s.n = ((char*)curbrk - (char*)up) / sizeof(union Hdr);
	free1(up + 1);
	return freep;
}

static void *
malloc1(usize nbytes)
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

void *
malloc(usize nbytes)
{
	void *p;

	lock(&arena);
	p = malloc1(nbytes);
	unlock(&arena);
	return p;
}

void
free(void *ap)
{
	if(ap == nil)
		return;
	lock(&arena);
	free1(ap);
	unlock(&arena);
}

static void
free1(void *ap)
{
	union Hdr *bp, *p;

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
	/*
	 * p, not bp: bp may now be inside p's block, and a search that starts
	 * from a header no longer on the list never comes back to it (K&R's).
	 */
	freep = p;
}
void *
mallocz(usize n, int clr)
{
	void *p;

	p = malloc(n);
	if(p != nil && clr)
		memset(p, 0, n);
	return p;
}

/* what a block can hold: what was asked for, rounded up to whole headers */
usize
msize(void *ap)
{
	if(ap == nil)
		return 0;
	return (((union Hdr*)ap - 1)->s.n - 1) * sizeof(union Hdr);
}

/*
 * The free blocks, for heap(1) to check the arena: each one's address
 * (its header's) and size in bytes, the first max of them, in the ring's
 * order from base, which is below the arena, so lowest first if the ring
 * is right. Returns how many there are.
 */
int
mallocholes(uintptr *addr, usize *len, int max)
{
	union Hdr *p;
	int n;

	n = 0;
	lock(&arena);
	if(freep != nil)
		for(p = base.s.next; p != &base; p = p->s.next){
			if(n < max){
				addr[n] = (uintptr)p;
				len[n] = p->s.n * sizeof(union Hdr);
			}
			n++;
		}
	unlock(&arena);
	return n;
}

/* a block's own size is in its header, so a smaller request keeps the block */
void *
realloc(void *ap, usize nbytes)
{
	union Hdr *bp;
	usize have;
	void *np;

	if(ap == nil)
		return malloc(nbytes);
	bp = (union Hdr*)ap - 1;
	have = (bp->s.n - 1) * sizeof(union Hdr);
	if(nbytes <= have)
		return ap;
	if((np = malloc(nbytes)) == nil)
		return nil;
	memmove(np, ap, have);
	free(ap);
	return np;
}
