#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * Waiting (docs/kernel.md, "Locks"): sleep and wakeup on a Rendez, Plan
 * 9's, and the sleeping lock, QLock. Then what a program waits with
 * (docs/abi.md): rendezvous, and semaphores on words in shared memory.
 *
 * sleep tests its condition holding the Rendez's lock, and wakeup takes the
 * same lock, so a wakeup can't fall between the test and the sleep: either
 * the sleeper sees the condition true, or it is on the Rendez by the time
 * the waker looks. The locks are ilocks because the waker is often an
 * interrupt handler. One process sleeps on a Rendez at a time.
 *
 * Lock order: a rendezvous group's lock or a segment's semalock, then a
 * Rendez's lock, then the process's rlock, then the run queue's (port.h).
 */

int
return0(void *v)
{
	USED(v);
	return 0;
}

void
sleep(Rendez *r, int (*cond)(void*), void *arg)
{
	int s;

	s = splhi();
	ilock(&r->l);
	ilock(&up->rlock);
	if(r->p != nil)
		panic("sleep: %s and %s on one rendez", r->p->name, up->name);
	if(cond(arg) || up->notepending || up->killed){
		iunlock(&up->rlock);
		iunlock(&r->l);
	}else{
		r->p = up;
		up->r = r;
		up->state = Wakeme;
		/* our place is saved before wakeup can see us; we're running on this stack until gotolabel */
		if(setlabel(&up->sched) == 0){
			iunlock(&up->rlock);
			iunlock(&r->l);
			gotolabel(&m->sched);
		}
		/*
		 * Whoever woke us held r's lock, and may not have let it go
		 * yet: wait until it has, since r may go when we return.
		 */
		ilock(&r->l);
		iunlock(&r->l);
	}
	if(up->notepending || up->killed){
		up->notepending = 0;
		splx(s);
		error(Eintr);
	}
	splx(s);
}

Proc*
wakeup(Rendez *r)
{
	Proc *p;

	ilock(&r->l);
	p = r->p;
	if(p != nil){
		ilock(&p->rlock);
		if(p->state != Wakeme || p->r != r)
			panic("wakeup: %s is %d, not asleep here", p->name, p->state);
		r->p = nil;
		p->r = nil;
		ready(p);
		iunlock(&p->rlock);
	}
	iunlock(&r->l);
	return p;
}

/* the timer of a process in tsleep: at interrupt level */
static void
twakeup(void *v)
{
	Proc *p;
	Rendez *r;

	p = v;
	r = p->trend;
	p->trend = nil;
	if(r != nil)
		wakeup(r);
}

static int
tfn(void *arg)
{
	return up->trend == nil || up->tfn(arg);
}

void
tsleep(Rendez *r, int (*cond)(void*), void *arg, u64 ms)
{
	if(up->timer.queued)
		timerdel(&up->timer);
	up->timer.when = archns() + ms*1000000;
	up->timer.f = twakeup;
	up->timer.arg = up;
	up->trend = r;
	up->tfn = cond;
	timeradd(&up->timer);
	if(waserror()){
		timerdel(&up->timer);
		up->trend = nil;
		nexterror();
	}
	sleep(r, tfn, arg);
	timerdel(&up->timer);
	up->trend = nil;
	poperror();
}

/*
 * tsleep that neither a note nor kill cuts short, for a wait that must
 * end only when the hardware's done (a device holding a buffer). A kill
 * that came before or comes during is kept for after; a note stays queued.
 */
void
tsleepkeep(Rendez *r, int (*cond)(void*), void *arg, u64 ms)
{
	int killed;

	killed = up->killed;
	up->killed = 0;
	if(!waserror()){
		tsleep(r, cond, arg, ms);
		poperror();
	}
	up->killed |= killed;
}

/*
 * A wait for the hardware to have forgotten something, of ms at least. A
 * note that came while the process ran ends a sleep at once, so there may
 * be several.
 */
void
waitms(u64 ms)
{
	Rendez r;
	u64 end, now;

	memset(&r, 0, sizeof r);
	end = archns() + ms*1000000;
	while((now = archns()) < end)
		tsleepkeep(&r, return0, nil, (end - now + 999999)/1000000);
}

/*
 * QLock: a lock held across waiting. One that's taken puts the process at
 * the end of the queue, and qunlock hands the lock straight to the first
 * waiting, so nobody can take it out of turn.
 */
void
qlock(QLock *q)
{
	int s;

	if(up == nil)
		panic("qlock with no process");
	s = splhi();
	ilock(&q->use);
	if(!q->locked){
		q->locked = 1;
		iunlock(&q->use);
		splx(s);
		return;
	}
	up->rnext = nil;
	if(q->tail != nil)
		q->tail->rnext = up;
	else
		q->head = up;
	q->tail = up;
	up->state = Queueing;
	up->psstate = "Qlock";
	iunlock(&q->use);
	sched();
	up->psstate = nil;
	splx(s);
}

int
canqlock(QLock *q)
{
	int got;

	ilock(&q->use);
	got = !q->locked;
	q->locked = 1;
	iunlock(&q->use);
	return got;
}

void
qunlock(QLock *q)
{
	Proc *p;

	ilock(&q->use);
	if(!q->locked)
		panic("qunlock: not locked");
	p = q->head;
	if(p != nil){
		q->head = p->rnext;
		if(q->head == nil)
			q->tail = nil;
		ready(p);	/* it holds the lock now */
	}else
		q->locked = 0;
	iunlock(&q->use);
}

/*
 * Rendezvous groups (rfork's RFREND). A process waiting in rendezvous is
 * on its group's chain for the tag, and sleeps on its sleepr (the sleep
 * call's: a process makes one call at a time).
 */
Rgrp*
newrgrp(void)
{
	Rgrp *g;

	g = malloc(sizeof *g);
	if(g == nil)
		error(Enomem);
	memset(g, 0, sizeof *g);
	g->ref.ref = 1;
	return g;
}

void
closergrp(Rgrp *g)
{
	if(g != nil && decref(&g->ref) == 0)
		free(g);	/* nobody can be waiting: a waiter holds a reference */
}

static int
rendok(void *v)
{
	return ((Proc*)v)->rendok;
}

/*
 * Plan 9's rendezvous: the first of two processes to come with a tag
 * waits; the second takes the first's value, gives it its own, and both
 * go on. The partner is woken holding the group's lock, so it can't be
 * leaving on a note at the same moment: it either got the value or is
 * still on the chain to be taken off.
 */
uintptr
krendezvous(uintptr tag, uintptr val)
{
	Rgrp *g;
	Proc *p, **l;
	uintptr r;

	g = up->rgrp;
	ilock(&g->l);
	for(l = &g->hash[tag % Rgrphash]; (p = *l) != nil; l = &p->rendnext)
		if(p->rendtag == tag){
			*l = p->rendnext;
			r = p->rendval;
			p->rendval = val;
			p->rendok = 1;
			wakeup(&p->sleepr);
			iunlock(&g->l);
			return r;
		}
	up->rendtag = tag;
	up->rendval = val;
	up->rendok = 0;
	up->rendnext = g->hash[tag % Rgrphash];
	g->hash[tag % Rgrphash] = up;
	iunlock(&g->l);

	up->psstate = "Rendez";
	if(waserror()){
		up->psstate = nil;
		ilock(&g->l);
		if(up->rendok){
			/* the partner came as the note did: the meeting happened */
			iunlock(&g->l);
			return up->rendval;
		}
		for(l = &g->hash[tag % Rgrphash]; *l != nil; l = &(*l)->rendnext)
			if(*l == up){
				*l = up->rendnext;
				break;
			}
		iunlock(&g->l);
		nexterror();
	}
	sleep(&up->sleepr, rendok, up);
	poperror();
	up->psstate = nil;
	/* the partner may be waking us still, if we saw it come without sleeping: not when we next sleep */
	ilock(&g->l);
	iunlock(&g->l);
	return up->rendval;
}

/*
 * Semaphores (Plan 9's): a count in a word of the program's memory, taken
 * and given back by atomic operations on it; the kernel is asked only to
 * wait for it and to wake the waiters. Waiters are found by the segment
 * holding the word, so processes sharing memory find each other. The
 * word is touched with interrupts on: it may fault.
 */
static int
canacquire(long *addr)
{
	long v;

	while((v = __atomic_load_n(addr, __ATOMIC_SEQ_CST)) > 0)
		if(__atomic_compare_exchange_n(addr, &v, v - 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
			return 1;
	return 0;
}

static int
semawoke(void *v)
{
	return !__atomic_load_n(&((Sema*)v)->waiting, __ATOMIC_ACQUIRE);
}

/* wake n of the processes waiting on addr */
static void
semwakeup(Segment *s, long *addr, long n)
{
	Sema *p;

	ilock(&s->semalock);
	for(p = s->sema; p != nil && n > 0; p = p->next)
		if(p->addr == addr && p->waiting){
			__atomic_store_n(&p->waiting, 0, __ATOMIC_RELEASE);
			wakeup(&p->r);
			n--;
		}
	iunlock(&s->semalock);
}

static void
semdequeue(Segment *s, Sema *phore)
{
	Sema **l;

	ilock(&s->semalock);
	for(l = &s->sema; *l != nil; l = &(*l)->next)
		if(*l == phore){
			*l = phore->next;
			break;
		}
	iunlock(&s->semalock);
}

/*
 * Take one from *addr, waiting if it's 0 and block is set: 1 if taken, 0
 * if not. With ms > 0, wait that long at most. A wakeup that a waiter
 * leaving without the count would waste (it timed out, or a note came) is
 * passed on to the next.
 */
int
ksemacquire(long *addr, int block, long ms)
{
	Segment *s;
	Sema phore;
	int acquired;
	u64 deadline, now;

	if(canacquire(addr))
		return 1;
	if(!block)
		return 0;
	s = seg(up, (uintptr)addr);
	if(s == nil)
		error(Ebadaddr);
	memset(&phore, 0, sizeof phore);
	phore.addr = addr;
	ilock(&s->semalock);
	phore.next = s->sema;
	s->sema = &phore;
	iunlock(&s->semalock);
	if(ms > Maxsemwait)
		ms = Maxsemwait;	/* in nanoseconds it would wrap */
	deadline = ms > 0 ? archns() + (u64)ms*1000000 : 0;
	acquired = 0;
	up->psstate = "Semacquire";
	if(waserror()){
		up->psstate = nil;
		semdequeue(s, &phore);
		if(!phore.waiting)
			semwakeup(s, addr, 1);
		nexterror();
	}
	for(;;){
		/* waiting, then the count: whoever gives to it adds to the count, then looks who's waiting */
		__atomic_store_n(&phore.waiting, 1, __ATOMIC_SEQ_CST);
		if(canacquire(addr)){
			acquired = 1;
			break;
		}
		if(ms > 0){
			now = archns();
			if(now >= deadline)
				break;
			tsleep(&phore.r, semawoke, &phore, (deadline - now + 999999) / 1000000);
		}else
			sleep(&phore.r, semawoke, &phore);
	}
	poperror();
	up->psstate = nil;
	semdequeue(s, &phore);
	if(!phore.waiting)
		semwakeup(s, addr, 1);
	return acquired;
}

/* give count back to *addr and wake as many waiters: the value after */
long
ksemrelease(long *addr, long count)
{
	Segment *s;
	long v;

	s = seg(up, (uintptr)addr);
	if(s == nil)
		error(Ebadaddr);
	v = __atomic_add_fetch(addr, count, __ATOMIC_SEQ_CST);
	semwakeup(s, addr, count);
	return v;
}
