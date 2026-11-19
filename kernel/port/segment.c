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
 * So far (N3) every page is the process's own: exec reads text and data
 * in, rfork copies every page there is (text, which nothing writes, is
 * shared outright). Copy-on-write, the image cache and commit come at N4.
 */

Segment*
newseg(int type, uintptr base, uintptr top)
{
	Segment *s;

	if(base & (PGSIZE-1) || top & (PGSIZE-1) || top < base)
		panic("newseg: [%#lx, %#lx)", base, top);
	s = malloc(sizeof *s);
	if(s == nil)
		error(Enomem);
	s->ref.ref = 1;
	s->type = type;
	s->base = base;
	s->top = top;
	s->nmap = (top - base + Ptesize*PGSIZE - 1) / (Ptesize*PGSIZE);
	if(s->nmap > 0){
		s->map = malloc(s->nmap * sizeof s->map[0]);
		if(s->map == nil){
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
				pagefree(pt->pages[j]);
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

Segment*
dupseg(Segment *s)
{
	Segment *n;
	Page **from, **to, *p;

	if(s->type == Stext){
		incref(&s->ref);	/* read-only: one copy does for both */
		return s;
	}
	n = newseg(s->type, s->base, s->top);
	if(waserror()){
		putseg(n);
		nexterror();
	}
	for(uintptr va = s->base; va < s->top; va += PGSIZE){
		from = segslot(s, va, 0);
		if(from == nil){
			va = s->base + (((va - s->base) / (Ptesize*PGSIZE)) + 1) * Ptesize*PGSIZE - PGSIZE;
			continue;
		}
		if(*from == nil)
			continue;
		p = pagealloc(0, Ouser);
		if(p == nil)
			error(Enomem);
		memmove(pageva(p), pageva(*from), PGSIZE);
		to = segslot(n, va, 1);
		*to = p;
	}
	poperror();
	return n;
}

/* brk: the top moves up (the map grows) or down (pages past it go) */
void
segresize(Segment *s, uintptr top)
{
	Pte **map;
	int nmap;

	if(top < s->base || top & (PGSIZE-1))
		panic("segresize");
	nmap = (top - s->base + Ptesize*PGSIZE - 1) / (Ptesize*PGSIZE);
	if(top < s->top)
		freefrom(s, top);
	if(nmap > s->nmap){
		map = malloc(nmap * sizeof map[0]);
		if(map == nil)
			error(Enomem);
		memmove(map, s->map, s->nmap * sizeof map[0]);
		free(s->map);
		s->map = map;
		s->nmap = nmap;
	}
	s->top = top;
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
 * Make the page holding va present for up, as a write or an
 * instruction fetch if asked: -1 if that's not allowed there, or there's
 * no memory for it.
 */
int
fault(uintptr va, int write, int exec)
{
	Segment *s;
	Page **slot, *p;
	int prot;

	s = seg(up, va);
	if(s == nil)
		return -1;
	if(s->type == Stext ? write : exec)
		return -1;
	va = PGTRUNC(va);
	if(waserror())
		return -1;
	slot = segslot(s, va, 1);
	poperror();
	if(*slot == nil){
		p = pagealloc(0, Ouser);
		if(p == nil)
			return -1;
		memset(pageva(p), 0, PGSIZE);
		*slot = p;
	}
	prot = s->type == Stext ? Mapexec : Mapwrite;
	return putmmu(va, pagepa(*slot), prot);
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

/* p's committed memory in KB: the pages in each of its segments (shared text counts once) */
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
