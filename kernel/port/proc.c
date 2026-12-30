#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * Processes: making them and their end (docs/kernel.md, "Processes").
 * A Proc and its kernel stack are allocated as it's made and freed by the
 * scheduler once it has switched away from it for the last time. Every
 * process is on the list procs, which ps and the pid lookup walk.
 *
 * Kernel processes (kprocs) run a kernel function on a stack of their own
 * and can sleep. User processes are made by rfork, and the first one by
 * userinit; when one ends, its parent learns of it through await, and its
 * own children become orphans, whose ends nobody hears.
 */

Proc *procs;
int nproc;
Proc *initproc;		/* process 1, whose end is the machine's */
static Lock proclock;	/* procs, nproc, nextpid */
static Lock famlock;	/* every parent and child: parent, nchild, waitq */
static Lock limitlock;	/* every Plimit's counts and limits, each process's plimit, each Segment's mtree and ncommit */
static int nextpid = 1;

static char *statename[] = {
	[Dead] = "Dead",
	[Ready] = "Ready",
	[Running] = "Running",
	[Wakeme] = "Wakeme",
	[Queueing] = "Queueing",
	[Moribund] = "Moribund",
};

Proc*
newproc(char *name)
{
	Proc *p;

	p = malloc(sizeof *p);
	if(p == nil)
		return nil;
	if(commit(Kstack >> PGSHIFT) < 0){
		free(p);
		return nil;
	}
	p->kstack = stackalloc();
	if(p->kstack == nil){
		uncommit(Kstack >> PGSHIFT);
		free(p);
		return nil;
	}
	kstrcpy(p->name, name, KNAMELEN);
	fpuinit(p);
	p->pri = p->basepri = Prinorm;
	p->lastcpu = p->wired = -1;
	p->big = 1;		/* it starts in the kernel */
	p->starttime = nsec();
	p->parentpid = 0;
	p->noteid = 0;
	p->egrp = nil;
	p->killed = 0;
	p->treekill = 0;
	p->nwait = 0;
	p->anc = nil;
	p->plimit = nil;
	p->pcharged = nil;
	p->fdlimit = Maxfd;
	ilock(&proclock);
	p->pid = nextpid++;
	p->next = procs;
	if(procs != nil)
		procs->prev = p;
	procs = p;
	nproc++;
	iunlock(&proclock);
	return p;
}

/* the scheduler, off p's stack for good; or rfork, giving up on a child it never started */
void
procfree(Proc *p)
{
	ilock(&proclock);
	if(p->prev != nil)
		p->prev->next = p->next;
	else
		procs = p->next;
	if(p->next != nil)
		p->next->prev = p->prev;
	nproc--;
	iunlock(&proclock);
	stackfree(p->kstack);
	uncommit(Kstack >> PGSHIFT);
	free(p->note);
	free(p->sysname[0]);
	free(p->sysname[1]);
	free(p);
}

/*
 * limit procs and limit mem (docs/kernel.md, "Limits"). A process's
 * children are counted in its plimit, and in every tree that one is
 * within; a child keeps the tree it was counted in (pcharged) until it
 * ends, and starts with its parent's plimit as its own. The segments a
 * process makes are counted in its plimit too (Segment.mtree), and keep
 * it until they go. A ctl's limit gives the process a tree of its own,
 * within the one it had, which its descendants alive and the memory they
 * hold join (adopt); or lowers the one it has.
 */
Plimit*
newplimit(Plimit *outer, int max, int owner)
{
	Plimit *l;

	l = malloc(sizeof *l);
	if(l == nil)
		return nil;
	l->ref.ref = 1;
	l->outer = outer;
	l->max = max;
	l->n = 0;
	l->owner = owner;
	l->mmax = Nomemlimit;
	l->mn = 0;
	return l;
}

void
putplimit(Plimit *l)
{
	Plimit *outer;

	while(l != nil && decref(&l->ref) == 0){
		outer = l->outer;
		free(l);
		l = outer;
	}
}

/* count a child of up's in its tree and those above; error if any is full */
static Plimit*
charge(void)
{
	Plimit *l, *x;
	int max;

	ilock(&limitlock);
	l = up->plimit;
	for(x = l; x != nil; x = x->outer)
		if(x->n >= x->max){
			max = x->max;
			iunlock(&limitlock);
			errorf("limit procs %d reached", max);
		}
	for(x = l; x != nil; x = x->outer)
		x->n++;
	if(l != nil)
		incref(&l->ref);
	iunlock(&limitlock);
	return l;
}

/* undo what charge did */
static void
discharge(Plimit *l)
{
	Plimit *x;

	ilock(&limitlock);
	for(x = l; x != nil; x = x->outer)
		x->n--;
	iunlock(&limitlock);
	putplimit(l);
}

/* p is ending, or was never started: it counts no more, and has no tree */
static void
unlimit(Proc *p)
{
	discharge(p->pcharged);
	putplimit(p->plimit);
	p->pcharged = p->plimit = nil;
}

int
proclimit(Proc *p)
{
	Plimit *x;
	int max;

	max = Maxproc;
	ilock(&limitlock);
	for(x = p->plimit; x != nil; x = x->outer)
		if(x->max < max)
			max = x->max;
	iunlock(&limitlock);
	return max;
}

static void adopt(Proc*, Plimit*);

/* p's own tree, made within the one it had, with its descendants moved in, if it hasn't one */
static Plimit*
owntree(Proc *p)
{
	Plimit *l;

	ilock(&limitlock);
	l = p->plimit;
	if(l != nil && l->owner == p->pid){
		iunlock(&limitlock);
		return l;
	}
	iunlock(&limitlock);
	l = newplimit(nil, Maxproc, p->pid);	/* Maxproc: no less than those around it */
	if(l == nil)
		error(Enomem);
	ilock(&proclock);
	ilock(&limitlock);
	l->outer = p->plimit;	/* p's reference to it is now l's */
	p->plimit = l;
	adopt(p, l);
	iunlock(&limitlock);
	iunlock(&proclock);
	return l;
}

void
setproclimit(Proc *p, int max)
{
	Plimit *l;
	int cur;

	cur = proclimit(p);
	if(max < 0 || max > cur)
		errorf("limit procs is %d: it can be lowered, not raised", cur);
	if(max == cur)
		return;		/* what ctl reads, written back, changes nothing */
	l = owntree(p);
	ilock(&limitlock);
	cur = Maxproc;
	for(Plimit *x = l; x != nil; x = x->outer)	/* again: another write may have lowered it meanwhile */
		if(x->max < cur)
			cur = x->max;
	if(max < cur)
		l->max = max;
	iunlock(&limitlock);
}

u64
memlimit(Proc *p)
{
	Plimit *x;
	u64 max;

	max = Nomemlimit;
	ilock(&limitlock);
	for(x = p->plimit; x != nil; x = x->outer)
		if(x->mmax < max)
			max = x->mmax;
	iunlock(&limitlock);
	return max;
}

void
setmemlimit(Proc *p, u64 max)
{
	Plimit *l;
	u64 cur;

	cur = memlimit(p);
	if(max > cur)
		errorf("limit mem is %llu: it can be lowered, not raised", cur);
	if(max == cur)
		return;
	l = owntree(p);
	ilock(&limitlock);
	cur = Nomemlimit;
	for(Plimit *x = l; x != nil; x = x->outer)	/* again: another write may have lowered it meanwhile */
		if(x->mmax < cur)
			cur = x->mmax;
	if(max < cur)
		l->mmax = max;
	iunlock(&limitlock);
}

/*
 * x is the tree one of p's descendants is counted in or counts its
 * children in, or a tree around that: if x, or a tree x is within, is
 * directly within old, it moves into l with all it counts (it was made by
 * a descendant of p's). limitlock is held.
 */
static void
movetree(Plimit *x, Plimit *old, Plimit *l)
{
	for(; x != nil && x->outer != old; x = x->outer)
		;
	if(x == nil || x == l)		/* outside old, old itself, or moved already */
		return;
	decref(&old->ref);	/* never the last: l->outer holds one */
	incref(&l->ref);
	x->outer = l;
	l->n += x->n;
	l->mn += x->mn;
}

/*
 * p's descendants alive now join l, p's new tree, as if made in it, and
 * the memory they and p hold with them: a process or segment counted in
 * the tree p had is counted in l instead (within it), and a tree a
 * descendant made there is moved inside l with all it counts. A segment
 * one of them shares with a process outside moves too, but only if it was
 * counted in old itself: one counted in a tree within old is moved with
 * that tree if that is a descendant's, and not otherwise (a #g segment
 * sized by a process outside p's tree mustn't bring that process's tree
 * in with it). proclock and limitlock are held. Other processes' seg[] are
 * read without a reference: safe because a segment is taken out of its
 * slot before it goes, and putseg takes limitlock (seguncommit) before it
 * frees it.
 */
static void
adopt(Proc *p, Plimit *l)
{
	Plimit *old;
	Proc *d, *a;
	Segment *s;

	old = l->outer;
	if(old == nil)
		return;
	for(d = procs; d != nil; d = d->next){
		if(d->kp)
			continue;
		for(a = d; a != nil && a != p; a = a->anc)
			;
		if(a != p)
			continue;
		if(d != p && d->pcharged == old){
			decref(&old->ref);
			incref(&l->ref);
			d->pcharged = l;
			l->n++;
		}else if(d != p)
			movetree(d->pcharged, old, l);
		if(d != p && d->plimit == old){
			decref(&old->ref);
			incref(&l->ref);
			d->plimit = l;
		}else
			movetree(d->plimit, old, l);
		for(int i = 0; i < Nseg; i++){
			if((s = d->seg[i]) == nil)
				continue;
			if(s->mtree == old){
				decref(&old->ref);
				incref(&l->ref);
				s->mtree = l;
				l->mn += s->ncommit;
			}
		}
	}
}

/*
 * s was made for p while p might have slept (rfork's copies, exec's new
 * segments), counted in the tree p was in then. If p has since been moved
 * into a tree within that one (adopt, which couldn't see s yet), s moves
 * in after it, counted in each tree between.
 */
void
segsettle(Segment *s, Proc *p)
{
	Plimit *x, *to;

	ilock(&limitlock);
	to = p->plimit;
	for(x = to; x != nil && x != s->mtree; x = x->outer)
		;
	if(s->mtree != nil && x != nil && to != s->mtree){
		for(x = to; x != s->mtree; x = x->outer)
			x->mn += s->ncommit;
		decref(&s->mtree->ref);	/* never the last: it is around to, which p holds */
		incref(&to->ref);
		s->mtree = to;
	}
	iunlock(&limitlock);
}

/* would n pages more pass the limit mem of x or a tree around it? *max, if so. limitlock is held */
static int
overmem(Plimit *x, usize n, u64 *max)
{
	for(; x != nil; x = x->outer)
		if(x->mmax != Nomemlimit && (x->mn + n) > (x->mmax >> PGSHIFT)){
			*max = x->mmax;
			return 1;
		}
	return 0;
}

/*
 * Every change to what a segment has committed comes here, so that its
 * tree's count and its own change together (adopt reads both): the
 * machine's commit first, then the trees'.
 */
int
trysegcommit(Segment *s, usize n, u64 *max)
{
	Plimit *x;
	int over;

	if(n == 0)
		return 0;	/* even in a tree already past its limit, which stops more, not what it has */
	ilock(&limitlock);
	over = overmem(s->mtree, n, max);
	iunlock(&limitlock);
	if(over)
		return 1;		/* before commit, which might drop cached images for nothing */
	if(commit(n) < 0)
		return -1;
	ilock(&limitlock);
	if(overmem(s->mtree, n, max)){
		iunlock(&limitlock);
		uncommit(n);
		return 1;
	}
	for(x = s->mtree; x != nil; x = x->outer)
		x->mn += n;
	s->ncommit += n;
	iunlock(&limitlock);
	return 0;
}

void
segcommit(Segment *s, usize n)
{
	u64 max;

	switch(trysegcommit(s, n, &max)){
	case -1:
		error(Enomem);
	case 1:
		errorf("limit mem %llu reached", max);
	}
}

void
seguncommit(Segment *s, usize n)
{
	Plimit *x;

	ilock(&limitlock);
	if(n > s->ncommit)
		panic("seguncommit: %lu of %lu", n, s->ncommit);
	for(x = s->mtree; x != nil; x = x->outer)
		x->mn -= n;
	s->ncommit -= n;
	iunlock(&limitlock);
	uncommit(n);
}

Proc*
pidproc(int pid)
{
	Proc *p;

	ilock(&proclock);
	for(p = procs; p != nil; p = p->next)
		if(p->pid == pid && p->state != Moribund && p->state != Dead)
			break;
	iunlock(&proclock);
	return p;
}

/* where a kernel process starts: the scheduler switched to it with interrupts off */
static void
kprocstart(void)
{
	spllo();
	up->kpfn(up->kparg);
	pexit(nil);
}

Proc*
kproc(char *name, void (*fn)(void*), void *arg)
{
	Proc *p;

	p = newproc(name);
	if(p == nil)
		return nil;
	p->kp = 1;
	p->kpfn = fn;
	p->kparg = arg;
	p->pri = p->basepri = Prikproc;
	labelinit(&p->sched, p->kstack, kprocstart);
	ready(p);
	return p;
}

/* rc's quoting (Plan 9's %q): bare if nothing in it needs quotes, else in '' with ' doubled */
static int
quote(char *buf, int n, char *s)
{
	int k, bare;

	bare = *s != 0;
	for(char *p = s; *p != 0; p++)
		if(*p <= ' ' || strchr("'`^#;&|<>(){}=$", *p) != nil)
			bare = 0;
	if(bare)
		return snprint(buf, n, "%s", s);
	k = 0;
	if(k < n-1)
		buf[k++] = '\'';
	for(char *p = s; *p != 0 && k < n-2; p++){
		if(*p == '\'' && k < n-3)
			buf[k++] = '\'';
		buf[k++] = *p;
	}
	if(k < n-1)
		buf[k++] = '\'';
	buf[k] = 0;
	return k;
}

/* tell the parent, and leave the children to themselves */
static void
family(char *msg)
{
	Waitq *wq;
	Proc *parent, *p;
	int k;
	u64 user, sys;

	wq = nil;
	if(up->parent != nil && !up->nowait && (wq = malloc(sizeof *wq)) != nil){
		wq->kticks = up->kticks + up->ckticks;		/* before the other: a tick between them mustn't make it the larger */
		wq->cputicks = up->cputicks + up->ccputicks;
		sys = wq->kticks * (1000/HZ);
		user = wq->cputicks * (1000/HZ) - sys;
		k = snprint(wq->msg, sizeof wq->msg, "%d %llu %llu %lld ", up->pid, user, sys,
			(nsec() - up->starttime) / 1000000);
		quote(wq->msg + k, sizeof wq->msg - k, msg);
	}
	ilock(&famlock);
	parent = up->parent;
	if(parent != nil && !up->nowait){
		parent->nchild--;
		if(wq != nil && parent->nwait < Maxwait){
			wq->next = parent->waitq;	/* order doesn't matter to await, so the newest first */
			parent->waitq = wq;
			parent->nwait++;
			wq = nil;
		}
	}
	up->parent = nil;
	ilock(&proclock);
	for(p = procs; p != nil; p = p->next){
		if(p->parent == up)
			p->parent = nil;
		if(p->anc == up)
			p->anc = up->anc;	/* still in the tree above, for killtree */
	}
	iunlock(&proclock);
	iunlock(&famlock);
	free(wq);			/* not kept: the parent has Maxwait waiting */
	if(parent != nil)
		wakeup(&parent->waitr);
}

/*
 * The machine's end, the files and disks seen to: off if it can be, which
 * in a virtual machine told to end by itself (archexit) comes second. Two
 * may come here, the power button's process and init: the first does it.
 */
static void
onlyone(void)
{
	static int begun;

	while(__atomic_exchange_n(&begun, 1, __ATOMIC_ACQ_REL))
		waitms(60000);
}

/* whether it can be turned off. It waits, and others run: so it's before the disks are seen to */
static int
halting(void)
{
	onlyone();
	return archpoweroffprep() == 0;
}

static noreturn void
halt(int off, int can)
{
	archstop();		/* what's running on the other CPUs goes no further */
	consseize();		/* one of them may have been painting */
	consflush(Csync);
	if(!off)
		archexit(0);
	print("torch: halted%s\n", can ? "" : ": it's safe to switch off");
	if(can){
		archpoweroff();
		print("torch: it won't go off, but it's safe to switch it off\n");
	}
	archhalt();
}

void
poweroff(void)
{
	int can;

	can = halting();
	devshutdown();
	halt(1, can);
}

void
reboot(void)
{
	onlyone();
	devshutdown();
	archstop();
	consseize();
	consflush(Csync);
	archreset();
}

void
pexit(char *msg)
{
	char buf[ERRMAX];
	Chan *c;
	Waitq *wq;
	Pgrp *pg;
	int canoff;

	canoff = 0;
	kstrcpy(buf, msg != nil ? msg : "", sizeof buf);
	/* nothing done on the way out is cut short: a close may wait (N4's 9P clunk) */
	up->killed = 0;
	up->notepending = 0;
	timerdel(&up->alarm);
	closefgrp(up->fgrp);
	up->fgrp = nil;
	ilock(&up->rlock);	/* nsread takes its reference under it */
	pg = up->pgrp;
	up->pgrp = nil;
	iunlock(&up->rlock);
	closepgrp(pg);
	closeegrp(up->egrp);
	up->egrp = nil;
	closergrp(up->rgrp);
	up->rgrp = nil;
	c = up->slash;
	up->slash = nil;
	cclose(c);
	c = up->dot;
	up->dot = nil;
	cclose(c);
	if(up == initproc){
		canoff = halting();
		devshutdown();	/* with its files closed, so the root can be marked clean */
	}
	freesegs(up);
	mmurelease(up);
	if(up == initproc){
		/* on a line of its own, after a prompt left by a shell that ended on Ctrl+D */
		if(conscol() != 0)
			print("\n");
		print("torch: init ended: %s\n", buf[0] ? buf : "ok");
		halt(0, canoff);
	}
	unlimit(up);			/* before the parent hears: it may fork again at once */
	if(!up->kp)
		family(buf);
	while((wq = up->waitq) != nil){
		up->waitq = wq->next;
		free(wq);
	}
	splhi();
	up->state = Moribund;
	sched();
	panic("pexit: %s came back", up->name);
}

/* await: the next child to end, as text, sleeping until one does */
static int
haswait(void *v)
{
	Proc *p;

	p = v;
	return p->waitq != nil || p->nchild == 0;
}

int
kawait(char *buf, int n)
{
	Waitq *volatile wq;
	int k;

	for(;;){
		ilock(&famlock);
		wq = up->waitq;
		if(wq != nil){
			up->waitq = wq->next;
			up->nwait--;
			iunlock(&famlock);
			break;
		}
		k = up->nchild;
		iunlock(&famlock);
		if(k == 0)
			error(Enochild);
		up->psstate = "Await";
		if(waserror()){
			up->psstate = nil;
			nexterror();
		}
		sleep(&up->waitr, haswait, up);
		poperror();
		up->psstate = nil;
	}
	k = strlen(wq->msg);
	if(k > n)
		k = n;
	if(waserror()){
		/* the copy faulted: the status is put back for the next await */
		ilock(&famlock);
		wq->next = up->waitq;
		up->waitq = wq;
		up->nwait++;
		iunlock(&famlock);
		nexterror();
	}
	memmove(buf, wq->msg, k);	/* it may wait, and another child end meanwhile */
	poperror();
	up->ccputicks += wq->cputicks;
	up->ckticks += wq->kticks;
	free(wq);
	return k;
}

/* the pid in p's Tos, through its stack segment's page (the Tos never crosses a page) */
static void
settospid(Proc *p)
{
	Page **pg;
	Tos *t;

	if(p->tos == 0 || p->seg[Sstack] == nil)
		return;
	pg = segslot(p->seg[Sstack], PGTRUNC(p->tos), 0);
	if(pg == nil || *pg == nil)
		return;
	t = (Tos*)((uchar*)pageva(*pg) + (p->tos & (PGSIZE-1)));
	t->pid = p->pid;
}

/*
 * rfork (docs/abi.md, "Constants"). With RFPROC, a child: a copy of the
 * caller's memory, and its files and namespace shared, copied or new as
 * the flags say; it returns from the call with 0. Without, the flags
 * change the caller.
 */
int
krfork(int flags)
{
	Proc *volatile p;
	Fgrp *f;
	Pgrp *pg, *opg;
	Egrp *eg;
	Rgrp *rg;
	Segment *s;
	Plimit *l;

	if((flags & (RFFDG|RFCFDG)) == (RFFDG|RFCFDG) || (flags & (RFNAMEG|RFCNAMEG)) == (RFNAMEG|RFCNAMEG))
		error(Ebadarg);
	if((flags & RFCNAMEG) && up->nomount)
		error(Enoattach);	/* a clean namespace shows all of / again */
	if(!(flags & RFPROC)){
		if(flags & (RFFDG|RFCFDG)){
			f = flags & RFFDG ? dupfgrp(up->fgrp) : newfgrp();
			closefgrp(up->fgrp);
			up->fgrp = f;
		}
		if(flags & (RFNAMEG|RFCNAMEG)){
			pg = flags & RFNAMEG ? duppgrp(up->pgrp) : newpgrp();
			ilock(&up->rlock);
			opg = up->pgrp;
			up->pgrp = pg;
			iunlock(&up->rlock);
			closepgrp(opg);
		}
		if(flags & (RFENVG|RFCENVG)){
			eg = flags & RFENVG ? dupegrp(up->egrp) : newegrp();
			closeegrp(up->egrp);
			up->egrp = eg;
		}
		if(flags & RFREND){
			rg = newrgrp();
			closergrp(up->rgrp);
			up->rgrp = rg;
		}
		if(flags & RFNOTEG)
			up->noteid = up->pid;
		if(flags & RFNOMNT)
			up->nomount = 1;
		return 0;		/* RFMEM without RFPROC: nothing to share with */
	}

	l = charge();
	p = newproc(up->name);
	if(p == nil){
		discharge(l);
		error(Enomem);
	}
	ilock(&proclock);
	ilock(&limitlock);
	p->pcharged = l;
	if(l != nil)
		incref(&l->ref);
	p->plimit = l;
	p->anc = up;	/* from now on a limit set above it, while it's made, counts it (adopt) */
	iunlock(&limitlock);
	iunlock(&proclock);
	if(waserror()){
		unlimit(p);
		freesegs(p);
		closefgrp(p->fgrp);
		ilock(&p->rlock);	/* p is on procs already: nsread may be after its pgrp */
		pg = p->pgrp;
		p->pgrp = nil;
		iunlock(&p->rlock);
		closepgrp(pg);
		closeegrp(p->egrp);
		closergrp(p->rgrp);
		cclose(p->slash);
		cclose(p->dot);
		procfree(p);
		nexterror();
	}
	for(int i = 0; i < Nseg; i++){
		if((s = up->seg[i]) == nil)
			continue;
		if((flags & RFMEM) && (i == Sdata || i == Sbss)){
			incref(&s->ref);	/* the same memory: how threads are made */
			p->seg[i] = s;
		}else
			p->seg[i] = dupseg(s);
	}
	/* the pages copied are shared now: our writes, and any sharing them whole, must fault to copy them */
	flushmmu();
	for(int i = 0; i < Nseg; i++)
		if(p->seg[i] != up->seg[i])
			procflushseg(up->seg[i]);
	if(up->tos != 0 && p->seg[Sstack] != nil)
		segunshare(p->seg[Sstack], up->tos);	/* settospid writes the child's through the direct map */
	if(flags & (RFFDG|RFCFDG))
		p->fgrp = flags & RFFDG ? dupfgrp(up->fgrp) : newfgrp();
	else{
		incref(&up->fgrp->ref);
		p->fgrp = up->fgrp;
	}
	if(flags & (RFNAMEG|RFCNAMEG))
		p->pgrp = flags & RFNAMEG ? duppgrp(up->pgrp) : newpgrp();
	else{
		incref(&up->pgrp->ref);
		p->pgrp = up->pgrp;
	}
	if(flags & (RFENVG|RFCENVG))
		p->egrp = flags & RFENVG ? dupegrp(up->egrp) : newegrp();
	else{
		incref(&up->egrp->ref);
		p->egrp = up->egrp;
	}
	if(flags & RFREND)
		p->rgrp = newrgrp();
	else{
		incref(&up->rgrp->ref);
		p->rgrp = up->rgrp;
	}
	poperror();
	incref(&up->slash->ref);
	p->slash = up->slash;
	incref(&up->dot->ref);
	p->dot = up->dot;
	p->tos = up->tos;
	p->pri = p->basepri = up->basepri;
	p->wired = up->wired;
	p->noteid = flags & RFNOTEG ? p->pid : up->noteid;
	p->notify = up->notify;
	p->parentpid = up->pid;
	p->nowait = (flags & RFNOWAIT) != 0;
	p->fdlimit = up->fdlimit;
	p->devmask[0] = up->devmask[0];
	p->devmask[1] = up->devmask[1];
	p->nomount = up->nomount || (flags & RFNOMNT) != 0;
	for(int i = 0; i < Nseg; i++)
		if(p->seg[i] != nil && p->seg[i] != up->seg[i])
			segsettle(p->seg[i], p);	/* a copy made before a limit set meanwhile moved p */
	if(up->treekill)
		p->killed = p->treekill = 1;	/* a killtree that came while the child was being made */
	ilock(&famlock);
	p->parent = up;
	if(!p->nowait)
		up->nchild++;
	iunlock(&famlock);
	forkchild(p, up->ureg);
	fpusave(p->fpstate);		/* the child starts with the parent's registers, as they are now */
	settospid(p);
	ready(p);
	return p->pid;
}

/*
 * Notes (docs/kernel.md, "Killing and notes"): posting one, and to a note
 * group. They are taken on the way back to user mode (uret, syscall.c).
 */
int
postnote(Proc *p, char *n)
{
	Rendez *r;
	Mach *mp;
	int s, posted;

	if(p == initproc && strncmp(n, "sys:", 4) != 0)
		return 0;		/* process 1 hears only its own faults */
	/*
	 * A process asleep is woken to see it (its sleep fails with Eintr).
	 * sleep and wakeup take the Rendez's lock and then rlock: here it's
	 * the other way, so the Rendez's is only taken if it's free, and
	 * otherwise both are let go for whoever has it to finish.
	 */
	s = splhi();
	for(;;){
		ilock(&p->rlock);
		r = p->r;
		if(r == nil || canilock(&r->l))
			break;
		iunlock(&p->rlock);
		archpause();
	}
	posted = 0;
	if(strcmp(n, "kill") == 0)
		p->killed = 1;		/* not queued: a full queue can't stop it */
	else{
		if(p->note == nil)
			p->note = malloc(Nnote * sizeof p->note[0]);
		if(p->note == nil || p->nnote >= Nnote)
			posted = -1;
		else{
			kstrcpy(p->note[p->nnote], n, NOTEMAX);
			p->nnote++;
		}
	}
	if(posted == 0){
		p->notepending = 1;
		if(r != nil && p->state == Wakeme && r->p == p){
			r->p = nil;
			p->r = nil;
			ready(p);
		}
	}
	if(r != nil)
		iunlock(&r->l);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);	/* the note, then where it is: uret looks the other way round */
	mp = __atomic_load_n(&p->mach, __ATOMIC_ACQUIRE);
	if(posted == 0 && mp != nil && mp != m)
		archresched(mp->machno);	/* in user mode there: uret will see to it */
	iunlock(&p->rlock);
	splx(s);
	return posted;
}

void
postnotepg(int noteid, char *n)
{
	Proc *p;

	ilock(&proclock);
	for(p = procs; p != nil; p = p->next)
		if(p->noteid == noteid && !p->kp && p->state != Moribund && p->state != Dead)
			postnote(p, n);
	iunlock(&proclock);
}

/*
 * Every process with t on its line of ancestors, and t: a tree's ends,
 * orphans included (an orphan's ancestor is its parent's), so a fork bomb
 * can be stopped. One made while this runs gets its parent's kill (krfork).
 */
void
killtree(Proc *t)
{
	Proc *p, *a;

	ilock(&proclock);
	for(p = procs; p != nil; p = p->next){
		if(p->kp || p->state == Moribund || p->state == Dead)
			continue;
		for(a = p; a != nil && a != t; a = a->anc)
			;
		if(a == t){
			postnote(p, "kill");
			p->treekill = 1;
		}
	}
	iunlock(&proclock);
}

/* the name of p's state, for #p's status: why it waits, when it says (Await, Read, Pipe...) */
char*
procstate(Proc *p)
{
	if(p->state == Wakeme && p->psstate != nil)
		return p->psstate;
	return statename[p->state];
}

/*
 * s has changed in a way other processes holding it may have mapped: a
 * page copied, or about to be given back. Each forgets its mappings when
 * it next runs (mmuswitch), or now if it's running: the CPUs that run them
 * are asked, and waited for. The caller holds s->lk, so none can have
 * them again until the change is made.
 */
void
procflushseg(Segment *s)
{
	Proc *p;
	Mach *mp;
	u64 cpus;

	if(s->ref.ref <= 1)
		return;
	cpus = 0;
	ilock(&proclock);
	for(p = procs; p != nil; p = p->next){
		if(p == up || p->kp)
			continue;
		for(int i = 0; i < Nseg; i++)
			if(p->seg[i] == s){
				/* newtlb, then where it is: mmuswitch looks the other way round */
				__atomic_store_n(&p->newtlb, 1, __ATOMIC_SEQ_CST);
				mp = __atomic_load_n(&p->mach, __ATOMIC_SEQ_CST);
				if(mp != nil && mp != m)
					cpus |= 1ULL << mp->machno;
				break;
			}
	}
	iunlock(&proclock);
	if(cpus != 0)
		tlbshoot(cpus);
}

/*
 * Would s, grown to [base, top), overlap another segment of a process
 * holding it? brk asks for a BSS that RFMEM shares: each process attaches
 * segments of its own, where the others' break may come to.
 */
int
segclash(Segment *s, uintptr base, uintptr top)
{
	Proc *p;
	Segment *t;
	int clash;

	clash = 0;
	ilock(&proclock);
	for(p = procs; p != nil && !clash; p = p->next){
		if(p->kp)
			continue;
		for(int i = 0; i < Nseg; i++)
			if(p->seg[i] == s){
				for(int j = 0; j < Nseg; j++)
					if((t = p->seg[j]) != nil && t != s && t->base < top && t->top > base)
						clash = 1;
				break;
			}
	}
	iunlock(&proclock);
	return clash;
}

/* the pid of the i-th live process, newest first; 0 past the end */
int
procnth(int i)
{
	Proc *p;
	int n, pid;

	n = 0;
	pid = 0;
	ilock(&proclock);
	for(p = procs; p != nil; p = p->next)
		if(p->state != Moribund && p->state != Dead){
			if(n == i){
				pid = p->pid;
				break;
			}
			n++;
		}
	iunlock(&proclock);
	return pid;
}
