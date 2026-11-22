#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * Waiting (docs/kernel.md, "Locks"): sleep and wakeup on a Rendez, Plan
 * 9's, and the sleeping lock, QLock.
 *
 * sleep tests its condition holding the Rendez's lock, and wakeup takes the
 * same lock, so a wakeup can't fall between the test and the sleep: either
 * the sleeper sees the condition true, or it is on the Rendez by the time
 * the waker looks. The locks are ilocks because the waker is often an
 * interrupt handler. One process sleeps on a Rendez at a time.
 *
 * Lock order: a Rendez's lock, then the process's rlock, then the run
 * queue's.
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
