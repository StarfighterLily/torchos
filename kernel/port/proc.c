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
	p->kstack = stackalloc();
	if(p->kstack == nil){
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
	free(p->note);
	free(p);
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
		if(wq != nil){
			wq->next = parent->waitq;	/* order doesn't matter to await, so the newest first */
			parent->waitq = wq;
		}
	}
	up->parent = nil;
	ilock(&proclock);
	for(p = procs; p != nil; p = p->next)
		if(p->parent == up)
			p->parent = nil;
	iunlock(&proclock);
	iunlock(&famlock);
	if(parent != nil)
		wakeup(&parent->waitr);
}

void
pexit(char *msg)
{
	char buf[ERRMAX];
	Chan *c;
	Waitq *wq;

	kstrcpy(buf, msg != nil ? msg : "", sizeof buf);
	timerdel(&up->alarm);
	closefgrp(up->fgrp);
	up->fgrp = nil;
	closepgrp(up->pgrp);
	up->pgrp = nil;
	closeegrp(up->egrp);
	up->egrp = nil;
	c = up->slash;
	up->slash = nil;
	cclose(c);
	c = up->dot;
	up->dot = nil;
	cclose(c);
	freesegs(up);
	mmurelease(up);
	if(up == initproc){
		print("torch: init ended: %s\n", buf[0] ? buf : "ok");
		archexit(0);
		print("torch: halted\n");
		archhalt();
	}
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
	Pgrp *pg;
	Egrp *eg;

	if((flags & (RFFDG|RFCFDG)) == (RFFDG|RFCFDG) || (flags & (RFNAMEG|RFCNAMEG)) == (RFNAMEG|RFCNAMEG))
		error(Ebadarg);
	if(flags & (RFMEM|RFREND|RFNOMNT))
		error(Enotyet);		/* shared memory, rendezvous groups: N4 */
	if(!(flags & RFPROC)){
		if(flags & (RFFDG|RFCFDG)){
			f = flags & RFFDG ? dupfgrp(up->fgrp) : newfgrp();
			closefgrp(up->fgrp);
			up->fgrp = f;
		}
		if(flags & (RFNAMEG|RFCNAMEG)){
			pg = flags & RFNAMEG ? duppgrp(up->pgrp) : newpgrp();
			closepgrp(up->pgrp);
			up->pgrp = pg;
		}
		if(flags & (RFENVG|RFCENVG)){
			eg = flags & RFENVG ? dupegrp(up->egrp) : newegrp();
			closeegrp(up->egrp);
			up->egrp = eg;
		}
		if(flags & RFNOTEG)
			up->noteid = up->pid;
		return 0;
	}

	p = newproc(up->name);
	if(p == nil)
		error(Enomem);
	if(waserror()){
		freesegs(p);
		closefgrp(p->fgrp);
		closepgrp(p->pgrp);
		closeegrp(p->egrp);
		cclose(p->slash);
		cclose(p->dot);
		procfree(p);
		nexterror();
	}
	for(int i = 0; i < Nseg; i++)
		if(up->seg[i] != nil)
			p->seg[i] = dupseg(up->seg[i]);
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
	if(p->note == nil)
		p->note = malloc(Nnote * sizeof p->note[0]);
	if(p->note == nil || p->nnote >= Nnote){
		iunlock(&p->rlock);
		splx(s);
		return -1;
	}
	kstrcpy(p->note[p->nnote++], n, NOTEMAX);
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

/* the name of p's state, for #p's status: why it waits, when it says (Await, Read, Pipe...) */
char*
procstate(Proc *p)
{
	if(p->state == Wakeme && p->psstate != nil)
		return p->psstate;
	return statename[p->state];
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

void
procdump(void)
{
	Proc *p;

	ilock(&proclock);
	for(p = procs; p != nil; p = p->next)
		print("%6d %-12s %-9s %-9s %3d\n", p->pid, p->name, statename[p->state],
			p->psstate != nil ? p->psstate : "", p->pri);
	iunlock(&proclock);
}
