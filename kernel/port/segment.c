#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * Segments and faults (docs/kernel.md, "Segments"). A process's address
 * space is its segments; the hardware's page tables are a cache of them,
 * filled in by fault as pages are touched.
 *
 * rfork shares text outright and every other page copy-on-write (docs/
 * kernel.md, "Copy-on-write rfork"): a page in more than one segment has
 * Page.ref > 1 and is mapped read-only, and the first write to it from
 * either side copies it, or just maps it writable if the other has let go.
 *
 * Every segment commits what it might come to need (docs/kernel.md,
 * "Commit"), when it's made and as it grows, and gives it back when it
 * goes: text, data and BSS their size (text until the image cache, when
 * it will be pages that can be read again), a stack Stackcommit and then
 * what it grows into. A segment shared by rfork counts again in the child,
 * since either may write every page.
 */

/* what a segment of this type and size commits when it's made */
static usize
segcommit(int type, uintptr base, uintptr top)
{
	if(type == Sstack)
		return Stackcommit >> PGSHIFT;
	return (top - base) >> PGSHIFT;
}

Segment*
newseg(int type, uintptr base, uintptr top)
{
	Segment *s;

	if(base & (PGSIZE-1) || top & (PGSIZE-1) || top < base)
		panic("newseg: [%#lx, %#lx)", base, top);
	s = malloc(sizeof *s);
	if(s == nil)
		error(Enomem);
	s->ncommit = segcommit(type, base, top);
	if(commit(s->ncommit) < 0){
		free(s);
		error(Enomem);
	}
	s->ref.ref = 1;
	s->type = type;
	s->base = base;
	s->top = top;
	s->nmap = (top - base + Ptesize*PGSIZE - 1) / (Ptesize*PGSIZE);
	if(s->nmap > 0){
		s->map = malloc(s->nmap * sizeof s->map[0]);
		if(s->map == nil){
			uncommit(s->ncommit);
			free(s);
			error(Enomem);
		}
	}
	return s;
}

/* free the pages at or above va */
static void
freefrom(Segment *s, uintptr va)
{
	Pte *pt;
	usize first;

	first = (va - s->base) >> PGSHIFT;
	for(int i = first / Ptesize; i < s->nmap; i++){
		if((pt = s->map[i]) == nil)
			continue;
		for(int j = (usize)i*Ptesize >= first ? 0 : first % Ptesize; j < Ptesize; j++)
			if(pt->pages[j] != nil){
				putpage(pt->pages[j]);
				pt->pages[j] = nil;
			}
		if((usize)i*Ptesize >= first){
			free(pt);
			s->map[i] = nil;
		}
	}
}

void
putseg(Segment *s)
{
	if(s == nil || decref(&s->ref) > 0)
		return;
	freefrom(s, s->base);
	uncommit(s->ncommit);
	free(s->map);
	free(s);
}

Page**
segslot(Segment *s, uintptr va, int alloc)
{
	usize n;
	Pte *pt;

	if(va < s->base || va >= s->top)
		panic("segslot: %#lx outside [%#lx, %#lx)", va, s->base, s->top);
	n = (va - s->base) >> PGSHIFT;
	pt = s->map[n / Ptesize];
	if(pt == nil){
		if(!alloc)
			return nil;
		pt = malloc(sizeof *pt);
		if(pt == nil)
			error(Enomem);
		s->map[n / Ptesize] = pt;
	}
	return &pt->pages[n % Ptesize];
}

/*
 * rfork: the child's copy of s. Its pages are shared, each with one
 * reference more; the caller flushes its own mappings, so that from now on
 * both sides map them read-only until they write.
 */
Segment*
dupseg(Segment *s)
{
	Segment *n;
	Page **from, **to, *p;
	usize more;

	if(s->type == Stext){
		incref(&s->ref);	/* read-only: one copy does for both */
		return s;
	}
	n = newseg(s->type, s->base, s->top);
	if(waserror()){
		putseg(n);
		nexterror();
	}
	if(s->ncommit > n->ncommit){
		/* a stack that has grown */
		more = s->ncommit - n->ncommit;
		if(commit(more) < 0)
			error(Enomem);
		n->ncommit += more;
	}
	for(uintptr va = s->base; va < s->top; va += PGSIZE){
		from = segslot(s, va, 0);
		if(from == nil){
			va = s->base + (((va - s->base) / (Ptesize*PGSIZE)) + 1) * Ptesize*PGSIZE - PGSIZE;
			continue;
		}
		if((p = *from) == nil)
			continue;
		to = segslot(n, va, 1);
		__atomic_add_fetch(&p->ref, 1, __ATOMIC_ACQ_REL);
		*to = p;
	}
	poperror();
	return n;
}

/*
 * s's own copy of the page at va if it's shared, so the kernel can write
 * it through the direct map without reaching anyone else's; its frame was
 * committed when s was. Error if there's no frame.
 */
void
segunshare(Segment *s, uintptr va)
{
	Page **slot, *p, *np;

	slot = segslot(s, PGTRUNC(va), 0);
	if(slot == nil || (p = *slot) == nil || __atomic_load_n(&p->ref, __ATOMIC_ACQUIRE) == 1)
		return;
	np = pagealloc(0, Ouser);
	if(np == nil)
		error(Enomem);
	memmove(pageva(np), pageva(p), PGSIZE);
	*slot = np;
	putpage(p);
}

/* brk: the top moves up (the map grows) or down (pages past it go) */
void
segresize(Segment *s, uintptr top)
{
	Pte **map;
	int nmap;
	usize more;

	if(top < s->base || top & (PGSIZE-1) || s->type == Sstack)
		panic("segresize");
	nmap = (top - s->base + Ptesize*PGSIZE - 1) / (Ptesize*PGSIZE);
	if(top < s->top){
		freefrom(s, top);
		uncommit((s->top - top) >> PGSHIFT);
		s->ncommit -= (s->top - top) >> PGSHIFT;
		s->top = top;
		return;
	}
	more = (top - s->top) >> PGSHIFT;
	if(commit(more) < 0)
		error(Enomem);
	if(nmap > s->nmap){
		map = malloc(nmap * sizeof map[0]);
		if(map == nil){
			uncommit(more);
			error(Enomem);
		}
		memmove(map, s->map, s->nmap * sizeof map[0]);
		free(s->map);
		s->map = map;
		s->nmap = nmap;
	}
	s->ncommit += more;
	s->top = top;
}

/* the stack is committed from its top down to va's page */
int
stackgrow(Segment *s, uintptr va)
{
	usize n;

	n = (s->top - PGTRUNC(va)) >> PGSHIFT;
	if(n <= s->ncommit)
		return 0;
	if(commit(n - s->ncommit) < 0)
		return -1;
	s->ncommit = n;
	return 0;
}

Segment*
seg(Proc *p, uintptr va)
{
	Segment *s;

	for(int i = 0; i < Nseg; i++)
		if((s = p->seg[i]) != nil && va >= s->base && va < s->top)
			return s;
	return nil;
}

void
freesegs(Proc *p)
{
	Segment *s;

	for(int i = 0; i < Nseg; i++){
		s = p->seg[i];
		p->seg[i] = nil;
		putseg(s);
	}
}

/*
 * Make the page holding va present for up, as a write or an instruction
 * fetch if asked: 0, or why not (Fbad...). A page not there yet is made
 * of zeros; one shared copy-on-write is mapped read-only, and a write to
 * it copies it unless this segment is the last to hold it.
 */
int
fault(uintptr va, int write, int exec)
{
	Segment *s;
	Page **slot, *p, *np;
	int prot;

	s = seg(up, va);
	if(s == nil)
		return Fbad;
	if(s->type == Stext ? write : exec)
		return Fbad;
	va = PGTRUNC(va);
	if(waserror())
		return Fnomem;
	slot = segslot(s, va, 1);
	poperror();
	if((p = *slot) == nil){
		if(s->type == Sstack && stackgrow(s, va) < 0)
			return Fstack;
		p = pagealloc(0, Ouser);
		if(p == nil)
			return Fnomem;
		memset(pageva(p), 0, PGSIZE);
		*slot = p;
	}
	if(s->type == Stext)
		prot = Mapexec;
	else if(__atomic_load_n(&p->ref, __ATOMIC_ACQUIRE) == 1)
		prot = Mapwrite;
	else if(!write)
		prot = 0;
	else{
		np = pagealloc(0, Ouser);
		if(np == nil)
			return Fnomem;	/* not for want of commit: the kernel has used its floor */
		memmove(pageva(np), pageva(p), PGSIZE);
		*slot = np;
		putpage(p);
		p = np;
		prot = Mapwrite;
	}
	return putmmu(va, pagepa(p), prot) < 0 ? Fnomem : 0;
}

/* every byte of [va, va+len) in up's segments, and writable if it's to be written */
void
validaddr(uintptr va, usize len, int write)
{
	Segment *s;
	uintptr a, end;

	end = va + len;
	if(end < va || end > USTKTOP)
		error(Ebadaddr);
	for(a = va; a < end || a == va; a = s->top){
		s = seg(up, a);
		if(s == nil || (write && s->type == Stext))
			error(Ebadaddr);
		if(len == 0)
			break;
	}
}

/* a string in user memory, checked a page at a time up to its end */
char*
validname(uintptr va)
{
	char *p;
	uintptr pg;

	pg = PGTRUNC(va);
	validaddr(va, 1, 0);
	for(p = (char*)va;; p++){
		if(PGTRUNC(p) != pg){
			pg = PGTRUNC(p);
			validaddr(pg, 1, 0);
		}
		if(*p == 0)
			break;
		if((uintptr)p - va >= Maxpath)
			error(Etoolong);
	}
	return (char*)va;
}

/* p's memory in KB: the pages in each of its segments (shared text counts once, a page shared copy-on-write in each) */
usize
segmemsize(Proc *p)
{
	Segment *s;
	Pte *pt;
	usize np;

	np = 0;
	for(int i = 0; i < Nseg; i++){
		s = p->seg[i];
		if(s == nil)
			continue;
		for(int j = 0; j < s->nmap; j++){
			if((pt = s->map[j]) == nil)
				continue;
			for(int k = 0; k < Ptesize; k++)
				if(pt->pages[k] != nil)
					np++;
		}
	}
	return np * (PGSIZE/1024);
}
