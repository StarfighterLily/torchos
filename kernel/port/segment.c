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
 * Text, attached segments, and with RFMEM data and BSS, are shared whole
 * instead: one Segment in several processes. Its lock keeps their faults
 * and changes apart, and a change one makes to the pages (a copy, a page
 * given back) makes the others forget their mappings (procflushseg).
 *
 * Every segment commits what it might come to need (docs/kernel.md,
 * "Commit"), when it's made and as it grows, and gives it back when it
 * goes: text, data and BSS their size, a stack Stackcommit and then what
 * it grows into. A segment rfork or exec copies (data, from a process or
 * from the image cache's) counts again in the copy, since either may
 * write every page; one shared whole (text, from the image cache;
 * attached; RFMEM's data and BSS) counts once. What a segment commits is
 * counted in the process tree it was made in too (limit mem), but for the
 * image cache's, which are the machine's.
 */

/* what a segment of this type and size commits when it's made */
static usize
segpages(int type, uintptr base, uintptr top)
{
	if(type == Sstack)
		return Stackcommit >> PGSHIFT;
	return (top - base) >> PGSHIFT;
}

Segment*
newseg(int type, uintptr base, uintptr top, Plimit *tree)
{
	Segment *s;

	if(base & (PGSIZE-1) || top & (PGSIZE-1) || top < base)
		panic("newseg: [%#lx, %#lx)", base, top);
	s = malloc(sizeof *s);
	if(s == nil)
		error(Enomem);
	memset(s, 0, sizeof *s);
	s->ref.ref = 1;
	s->type = type;
	s->base = base;
	s->top = top;
	s->mtree = tree;
	if(tree != nil)
		incref(&tree->ref);
	s->nmap = (top - base + Ptesize*PGSIZE - 1) / (Ptesize*PGSIZE);
	if(s->nmap > 0){
		s->map = malloc(s->nmap * sizeof s->map[0]);
		if(s->map == nil){
			putseg(s);
			error(Enomem);
		}
	}
	if(waserror()){
		putseg(s);
		nexterror();
	}
	segcommit(s, segpages(type, base, top));
	poperror();
	return s;
}

/* a device's memory: there are no pages of ours in it */
Segment*
newphysseg(uintptr base, uintptr pa, usize len, int prot, void (*freed)(Segment*))
{
	Segment *s;

	s = newseg(Sphys, base, base, nil);
	s->top = base + len;
	s->pa = pa;
	s->prot = prot;
	s->freed = freed;
	return s;
}

/* free the pages in [from, to), and each Pte the range empties: one it covers, or ends at the segment's top */
static void
freerange(Segment *s, uintptr from, uintptr to)
{
	Pte *pt;
	usize first, last, lo, hi;

	first = (from - s->base) >> PGSHIFT;
	last = (to - s->base) >> PGSHIFT;
	for(usize i = first / Ptesize; i < (usize)s->nmap && i*Ptesize < last; i++){
		if((pt = s->map[i]) == nil)
			continue;
		lo = i*Ptesize >= first ? 0 : first % Ptesize;
		hi = (i+1)*Ptesize <= last ? Ptesize : last % Ptesize;
		for(usize j = lo; j < hi; j++)
			if(pt->pages[j] != nil){
				putpage(pt->pages[j]);
				pt->pages[j] = nil;
			}
		if(lo == 0 && (hi == Ptesize || to >= s->top)){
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
	if(s->named)
		gsegfreed(s);
	if(s->freed != nil)
		s->freed(s);
	if(s->map != nil)
		freerange(s, s->base, s->top);
	seguncommit(s, s->ncommit);
	putplimit(s->mtree);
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
 * reference more; the caller flushes its own mappings, and those of any
 * process sharing s whole, so that from now on all map them read-only
 * until they write. Text and attached segments aren't copied but shared.
 */
Segment*
dupseg(Segment *s)
{
	Segment *n;
	Page **from, **to, *p;
	usize more;

	if(s->type == Stext || s->type == Sshared || s->type == Sphys){
		incref(&s->ref);
		return s;
	}
	n = newseg(s->type, s->base, s->top, up->plimit);	/* the child's tree is its parent's */
	qlock(&s->lk);
	if(waserror()){
		qunlock(&s->lk);
		putseg(n);
		nexterror();
	}
	if(s->ncommit > n->ncommit){
		/* a stack that has grown */
		more = s->ncommit - n->ncommit;
		segcommit(n, more);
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
	qunlock(&s->lk);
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

/*
 * brk: the top moves up (the map grows) or down (pages past it go); the
 * caller holds s->lk. Whoever has the pages mapped forgets them before
 * they're given back.
 */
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
		flushmmu();
		procflushseg(s);
		freerange(s, top, s->top);
		seguncommit(s, (s->top - top) >> PGSHIFT);
		s->top = top;
		return;
	}
	more = (top - s->top) >> PGSHIFT;
	segcommit(s, more);
	if(nmap > s->nmap){
		map = malloc(nmap * sizeof map[0]);
		if(map == nil){
			seguncommit(s, more);
			error(Enomem);
		}
		memmove(map, s->map, s->nmap * sizeof map[0]);
		free(s->map);
		s->map = map;
		s->nmap = nmap;
	}
	s->top = top;
}

/* the stack is committed from its top down to va's page */
int
stackgrow(Segment *s, uintptr va)
{
	usize n;
	u64 max;

	n = (s->top - PGTRUNC(va)) >> PGSHIFT;
	if(n <= s->ncommit)
		return 0;
	return trysegcommit(s, n - s->ncommit, &max);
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
static int
fault1(Segment *s, uintptr va, int write)
{
	Page **slot, *p, *np;
	int prot, r, big;

	if(va >= s->top)
		return Fbad;		/* brk moved the top while we waited for the lock */
	if(s->type == Sphys)
		return putmmu(va, s->pa + (va - s->base), Mapwrite | s->prot) < 0 ? Fnomem : 0;
	if(waserror())
		return Fnomem;
	slot = segslot(s, va, 1);
	poperror();
	if((p = *slot) == nil){
		if(s->type == Sstack){
			/* commit may empty the caches, which is the big lock's business */
			big = up->big;
			if(!big)
				biglock();
			r = stackgrow(s, va);
			if(!big)
				bigunlock();
			if(r != 0)
				return r < 0 ? Fstack : Fstacklimit;
		}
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
		/*
		 * Any sharing s whole may have the old page mapped, and until
		 * rfork's flush reaches it, writable: before it's copied, so
		 * that nothing more is written there, or read once it's gone.
		 */
		procflushseg(s);
		memmove(pageva(np), pageva(p), PGSIZE);
		*slot = np;
		putpage(p);
		p = np;
		prot = Mapwrite;
	}
	return putmmu(va, pagepa(p), prot) < 0 ? Fnomem : 0;
}

/*
 * A fault doesn't need the big lock: up's own list of segments only up
 * changes, a segment's map and pages have its QLock, and the page tables
 * are up's.
 */
int
fault(uintptr va, int write, int exec)
{
	Segment *s;
	int r;

	s = seg(up, va);
	if(s == nil)
		return Fbad;
	if(s->type == Stext ? write : exec)
		return Fbad;
	qlock(&s->lk);
	r = fault1(s, PGTRUNC(va), write);
	qunlock(&s->lk);
	return r;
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

/*
 * A copy of a string in user memory, checked a page at a time up to its
 * end. It's read once, here: another process sharing the memory may
 * change it at any moment. The copy lasts as long as the system call.
 */
char*
validname(uintptr va)
{
	char *k, *p;
	uintptr pg;
	int i;

	i = up->sysname[0] != nil;
	if(up->sysname[i] != nil)
		panic("validname: a third name");
	k = malloc(Maxpath + 1);
	if(k == nil)
		error(Enomem);
	up->sysname[i] = k;
	pg = PGTRUNC(va);
	validaddr(va, 1, 0);
	for(p = (char*)va;; p++){
		if(PGTRUNC(p) != pg){
			pg = PGTRUNC(p);
			validaddr(pg, 1, 0);
		}
		if((*k++ = *p) == 0)
			break;
		if((uintptr)p - va >= Maxpath)
			error(Etoolong);
	}
	return up->sysname[i];
}

void
freenames(void)
{
	for(int i = 0; i < (int)nelem(up->sysname); i++){
		free(up->sysname[i]);
		up->sysname[i] = nil;
	}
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

/* does [base, top) overlap any of up's segments? The stack's is its whole reservation */
static Segment*
overlap(uintptr base, uintptr top)
{
	Segment *s;

	for(int i = 0; i < Nseg; i++)
		if((s = up->seg[i]) != nil && s->base < top && s->top > base)
			return s;
	return nil;
}

/* the first free slot for an attached segment, or Nseg */
static int
attachslot(void)
{
	int slot;

	for(slot = Sattach; slot < Nseg && up->seg[slot] != nil; slot++)
		;
	return slot;
}

/* segattach of a name in #g: the segment at its own address, shared with every child as "shared" is */
static uintptr
gattach(Segment *s)
{
	int slot;

	slot = attachslot();
	if(slot == Nseg || overlap(s->base, s->top) != nil){
		putseg(s);
		error(slot == Nseg ? Enovmem : Esoverlap);
	}
	up->seg[slot] = s;
	return s->base;
}

/*
 * segattach (docs/abi.md): anonymous memory, shared with the children
 * rfork makes from now on, with or without RFMEM. With va 0 it goes below
 * the lowest segment already placed under USEGTOP, the way down from
 * there; else at va, which must not overlap anything. Committed whole.
 * Or a segment named in #g, which has its own place and memory; or "fb",
 * the screen, whole (devfb.c).
 */
uintptr
ksegattach(int attr, char *class, uintptr va, usize len)
{
	char name[Maxelem+1];
	Segment *s;
	uintptr top;
	int slot, fb;

	if(attr != 0)
		error(Ebadarg);
	fb = strcmp(class, "fb") == 0;
	if(fb){
		if(!devunmasked(up, 'v'))
			error(Enoattach);
		if(fbseglen() == 0)
			error(Enoscreen);
		if(len > fbseglen() || (va & (PGSIZE-1)))
			error(Ebadarg);
		len = fbseglen();
	}else if(strcmp(class, "shared") != 0){
		/* a copy: #g looks the name up under its lock, where the user's memory mustn't be touched */
		if(strlen(class) > Maxelem)
			error(Esegclass);
		kstrcpy(name, class, sizeof name);
		s = gsegattach(name, va, len);
		if(s == nil)
			error(Esegclass);
		return gattach(s);
	}
	if(len == 0 || len > USEGTOP)
		error(Ebadarg);
	len = PGROUND(len);
	slot = attachslot();
	if(slot == Nseg)
		error(Enovmem);
	if(va == 0){
		top = USEGTOP;
		while(top >= UTZERO + len && (s = overlap(top - len, top)) != nil)
			top = s->base;
		if(top < UTZERO + len)
			error(Enomem);
		va = top - len;
	}else{
		len = PGROUND(va + len) - PGTRUNC(va);
		va = PGTRUNC(va);
		if(va < UTZERO || va + len < va || va + len > USEGTOP)
			error(Ebadarg);
		if(overlap(va, va + len) != nil)
			error(Esoverlap);
	}
	s = fb ? fbsegattach(va, len) : newseg(Sshared, va, va + len, up->plimit);
	if(overlap(va, va + len) != nil){
		/* it waited, and a process sharing the BSS has grown it meanwhile */
		putseg(s);
		error(Esoverlap);
	}
	up->seg[slot] = s;
	return va;
}

/* segdetach: the attached segment holding va goes from up */
void
ksegdetach(uintptr va)
{
	Segment *s;

	for(int i = Sattach; i < Nseg; i++)
		if((s = up->seg[i]) != nil && va >= s->base && va < s->top){
			up->seg[i] = nil;
			flushmmu();
			putseg(s);
			return;
		}
	error(Enoseg);
}

/*
 * segfree: the whole pages in [va, va+len) are given back; touched again,
 * they're zeros. What they committed stays committed: they may be.
 */
void
ksegfree(uintptr va, usize len)
{
	Segment *s;
	uintptr from, to;

	from = PGROUND(va);
	to = PGTRUNC(va + len);
	if(va + len < va)
		error(Ebadarg);
	s = seg(up, va);
	if(s == nil || s->type == Stext || s->type == Sphys || to > s->top)
		error(Ebadaddr);
	if(from >= to)
		return;
	qlock(&s->lk);
	flushmmu();
	procflushseg(s);
	freerange(s, from, to);
	qunlock(&s->lk);
}
