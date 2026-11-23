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
static Lock limitlock;	/* every Plimit's n and max, and each process's plimit */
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
	p->pri = Prinorm;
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
	free(p);
}

/*
 * limit procs (docs/kernel.md, "Limits"). A process's children are counted
 * in its plimit, and in every tree that one is within; a child keeps the
 * tree it was counted in (pcharged) until it ends, and starts with its
 * parent's plimit as its own. A ctl's limit procs gives the process a
 * tree of its own, within the one it had, which its descendants alive
 * join (adopt); or lowers the one it has.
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
	return l;
}

static void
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
	ilock(&limitlock);
	l = p->plimit;
	if(l != nil && l->owner == p->pid){
		l->max = max;
		iunlock(&limitlock);
		return;
	}
	iunlock(&limitlock);
	l = newplimit(nil, max, p->pid);
	if(l == nil)
		error(Enomem);
	ilock(&proclock);
	ilock(&limitlock);
	l->outer = p->plimit;	/* p's reference to it is now l's */
	p->plimit = l;
	adopt(p, l);
	iunlock(&limitlock);
	iunlock(&proclock);
}

/*
 * p's descendants alive now join l, p's new tree, as if made in it: one
 * counted in the tree p had is counted in l instead (within it), and a
 * tree a descendant made there is moved inside l with all it counts.
 * proclock and limitlock are held.
 */
static void
adopt(Proc *p, Plimit *l)
{
	Plimit *old, *x;
	Proc *d, *a;

	old = l->outer;
	if(old == nil)
		return;
	for(d = procs; d != nil; d = d->next){
		if(d == p || d->kp || d->pcharged == nil)
			continue;
		for(a = d->anc; a != nil && a != p; a = a->anc)
			;
		if(a != p)
			continue;
		if(d->pcharged == old){
			decref(&old->ref);	/* never the last: l->outer holds one */
			incref(&l->ref);
			d->pcharged = l;
			l->n++;
		}else{
			for(x = d->pcharged; x != nil && x->outer != old; x = x->outer)
				;
			if(x != nil && x != l){		/* l: a tree moved already */
				decref(&old->ref);
				incref(&l->ref);
				x->outer = l;
				l->n += x->n;
			}
		}
		if(d->plimit == old){
			decref(&old->ref);
			incref(&l->ref);
			d->plimit = l;
		}
	}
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
	p->pri = Prikproc;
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
		sys = up->kticks * (1000/HZ);
		user = up->cputicks * (1000/HZ) - sys;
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

void
pexit(char *msg)
{
	char buf[ERRMAX];
	Chan *c;
	Waitq *wq;
	Pgrp *pg;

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
	freesegs(up);
	mmurelease(up);
	if(up == initproc){
		/* on a line of its own, after a prompt left by a shell that ended on Ctrl+D */
		if(conscol() != 0)
			print("\n");
		print("torch: init ended: %s\n", buf[0] ? buf : "ok");
		consflush(Csync);
		archexit(0);
		print("torch: halted\n");
		archhalt();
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
	Waitq *wq;
	int k;

	for(;;){
		ilock(&famlock);
		wq = up->waitq;
		if(wq != nil){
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
	memmove(buf, wq->msg, k);	/* may fault, and fail: the status stays for the next await */
	ilock(&famlock);
	up->waitq = wq->next;		/* still first: only this process takes from its queue */
	up->nwait--;
	iunlock(&famlock);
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
	p->pcharged = l;
	if(l != nil)
		incref(&l->ref);
	p->plimit = l;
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
	p->pri = up->pri;
	p->noteid = flags & RFNOTEG ? p->pid : up->noteid;
	p->notify = up->notify;
	p->parentpid = up->pid;
	p->nowait = (flags & RFNOWAIT) != 0;
	p->fdlimit = up->fdlimit;
	p->devmask[0] = up->devmask[0];
	p->devmask[1] = up->devmask[1];
	p->nomount = up->nomount || (flags & RFNOMNT) != 0;
	p->anc = up;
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
	int s;

	if(p == initproc && strncmp(n, "sys:", 4) != 0)
		return 0;		/* process 1 hears only its own faults */
	s = splhi();
	ilock(&p->rlock);
	if(strcmp(n, "kill") == 0)
		p->killed = 1;		/* not queued: a full queue can't stop it */
	else{
		if(p->note == nil)
			p->note = malloc(Nnote * sizeof p->note[0]);
		if(p->note == nil || p->nnote >= Nnote){
			iunlock(&p->rlock);
			splx(s);
			return -1;
		}
		kstrcpy(p->note[p->nnote++], n, NOTEMAX);
	}
	p->notepending = 1;
	/*
	 * A process asleep is woken to see it (its sleep fails with Eintr).
	 * The lock order here is rlock then the Rendez's, sleep's the other
	 * way: with one CPU and interrupts off neither can be waiting for
	 * the other. N6 has to do better.
	 */
	r = p->r;
	if(r != nil && p->state == Wakeme){
		ilock(&r->l);
		if(r->p == p){
			r->p = nil;
			p->r = nil;
			ready(p);
		}
		iunlock(&r->l);
	}
	iunlock(&p->rlock);
	splx(s);
	return 0;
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
 * page copied or given back. Each forgets its mappings when it next runs
 * (mmuswitch). Only one CPU runs processes until N6, so none is running
 * now; then this becomes a TLB shootdown to the CPUs running them.
 */
void
procflushseg(Segment *s)
{
	Proc *p;

	if(s->ref.ref <= 1)
		return;
	ilock(&proclock);
	for(p = procs; p != nil; p = p->next){
		if(p == up || p->kp)
			continue;
		for(int i = 0; i < Nseg; i++)
			if(p->seg[i] == s){
				p->newtlb = 1;
				break;
			}
	}
	iunlock(&proclock);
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
