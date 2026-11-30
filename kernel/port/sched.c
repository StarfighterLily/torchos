#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * The scheduler (docs/kernel.md, "Scheduling"), Plan 9's shape. Each CPU
 * runs schedinit's loop on a stack of its own; a process gives up the CPU
 * by saving its place (setlabel) and going back to that loop (gotolabel),
 * which deals with the process it left and picks the next. Two switches
 * where one would do, so that no process ever frees, or is readied while
 * still running on, the stack it's using.
 *
 * Each CPU has a run queue: sixteen priorities, each first in first out;
 * the highest that isn't empty runs. A process is readied on the CPU it
 * was last on, for what that has in its caches, unless that one is busy
 * and another is idle; and a CPU with nothing to run takes the longest
 * waiting process of the CPU with the longest queue.
 *
 * A process is only taken off the CPU when it asks (sched, sleep, a
 * QLock, its end), or on the way back to user mode (uret): at the end of
 * its slice (a tick, 10 ms) if another as good is ready, or when one of a
 * higher priority is, once it has had a millisecond. A kernel process runs
 * until it waits. A user process that uses a whole slice (found running by
 * two ticks, without waiting) drops a priority,
 * as far as Primin; one that waits gets back the one it started with, as
 * does one that has been ready for a second and not run.
 */

typedef struct Schedq Schedq;
struct Schedq {
	Lock	l;
	Proc	*head[Npri];
	Proc	*tail[Npri];
	u32	bits;		/* which of those aren't empty */
	int	n;
} __attribute__((aligned(64)));

static Schedq runq[Maxmach];
static u64 idlecpus;		/* a bit a CPU that is halted with nothing to run, or about to be */

u64 onlinecpus;
int ncpu;

void procfree(Proc*);

static void
enqueue(int cpu, Proc *p)
{
	Schedq *q;
	int pri;

	q = &runq[cpu];
	ilock(&q->l);
	pri = p->pri;
	p->state = Ready;
	p->rnext = nil;
	p->readyat = ticks;
	if(q->tail[pri] != nil)
		q->tail[pri]->rnext = p;
	else
		q->head[pri] = p;
	q->tail[pri] = p;
	q->bits |= 1U << pri;
	q->n++;
	iunlock(&q->l);
}

/* take p, after prev, off q's list for pri; q's lock is held */
static void
unqueue(Schedq *q, int pri, Proc *p, Proc *prev)
{
	if(prev != nil)
		prev->rnext = p->rnext;
	else
		q->head[pri] = p->rnext;
	if(q->tail[pri] == p)
		q->tail[pri] = prev;
	if(q->head[pri] == nil)
		q->bits &= ~(1U << pri);
	q->n--;
}

/*
 * The first process on a CPU's queue that this CPU may run, now its own.
 * One still on a CPU (readied by a wakeup before the CPU it slept on got
 * off its stack) is left until it's off.
 */
static Proc*
take(int cpu)
{
	Schedq *q;
	Proc *p, *prev;
	int me, wired;

	q = &runq[cpu];
	if(__atomic_load_n(&q->n, __ATOMIC_RELAXED) == 0)
		return nil;
	me = m->machno;
again:
	ilock(&q->l);
	for(int pri = Npri-1; pri >= 0; pri--){
		prev = nil;
		for(p = q->head[pri]; p != nil; prev = p, p = p->rnext){
			if(__atomic_load_n(&p->mach, __ATOMIC_ACQUIRE) != nil)
				continue;
			wired = __atomic_load_n(&p->wired, __ATOMIC_RELAXED);	/* once: ctl may change it */
			if(wired >= 0 && wired != me){
				if(cpu != me)
					continue;
				/* wired since it was put here: to where it belongs */
				unqueue(q, pri, p, prev);
				iunlock(&q->l);
				enqueue(wired, p);
				archresched(wired);
				goto again;
			}
			unqueue(q, pri, p, prev);
			p->mach = m;
			iunlock(&q->l);
			return p;
		}
	}
	iunlock(&q->l);
	return nil;
}

void
schedwire(Proc *p, int cpu)
{
	Mach *mp;
	int s;

	p->wired = cpu;
	if(cpu < 0)
		return;
	if(p == up){
		sched();
		return;
	}
	/* one running goes there at its next way out to user mode; one ready here or asleep, when it would run */
	s = splhi();
	__atomic_thread_fence(__ATOMIC_SEQ_CST);	/* wired, then where it is: take looks the other way round */
	mp = __atomic_load_n(&p->mach, __ATOMIC_ACQUIRE);
	if(mp != nil && mp->machno != cpu){
		mp->needsched = 1;
		if(mp != m)
			archresched(mp->machno);
	}
	splx(s);
}

/* a process from the CPU with the most waiting */
static Proc*
steal(void)
{
	Proc *p;
	int best, n, most;

	best = -1;
	most = 0;
	for(int i = 0; i < ncpu; i++){
		n = __atomic_load_n(&runq[i].n, __ATOMIC_RELAXED);
		if(i != m->machno && n > most){
			best = i;
			most = n;
		}
	}
	if(best < 0)
		return nil;
	if((p = take(best)) != nil)
		return p;
	/* none of those may run here (they're wired there): the others, then */
	for(int i = 0; i < ncpu; i++)
		if(i != m->machno && i != best && (p = take(i)) != nil)
			return p;
	return nil;
}

/* claim an idle CPU: its number, or -1 */
static int
idlecpu(int want)
{
	u64 idle, bit;
	int i;

	while((idle = __atomic_load_n(&idlecpus, __ATOMIC_SEQ_CST)) != 0){
		i = want;
		if(want < 0 || !(idle & 1ULL<<want))
			i = __builtin_ctzll(idle);
		bit = 1ULL << i;
		if(__atomic_fetch_and(&idlecpus, ~bit, __ATOMIC_SEQ_CST) & bit)
			return i;
	}
	return -1;
}

/*
 * p can run. The CPU it goes to is the one it's wired to; or still on; or
 * was on, if that's idle; or any that is; or the one it was on.
 */
void
ready(Proc *p)
{
	Mach *mp;
	int cpu, s, other;

	s = splhi();
	if(p->state != Running){
		/* it waited */
		p->ranticks = 0;
		if(p->basepri > p->pri)
			p->pri = p->basepri;
	}
	if(ncpu <= 1)
		cpu = 0;
	else if((cpu = p->wired) < 0){
		mp = __atomic_load_n(&p->mach, __ATOMIC_ACQUIRE);	/* once: that CPU may be letting it go */
		if(mp != nil)
			cpu = mp->machno;
		else if((cpu = idlecpu(p->lastcpu)) < 0)
			cpu = p->lastcpu >= 0 ? p->lastcpu : m->machno;
	}
	enqueue(cpu, p);
	if(ncpu > 1 && cpu != m->machno)
		archresched(cpu);	/* it's idle, or may have to give way (preempt) */
	else{
		preempt();
		/* one that went idle just now can have it, if this CPU is busy with another */
		if(ncpu > 1 && up != nil && p->wired < 0 && (other = idlecpu(-1)) >= 0)
			archresched(other);
	}
	splx(s);
}

/*
 * A process has become ready for this CPU, or may have: if it's better
 * than the one running, that one gives way on its way back to user mode,
 * once it has run for a millisecond; until then the tick will see to it.
 * Without that least turn, a process that wakes another as fast as it can
 * starves whatever it preempts (docs/log.md, Flare's cat /dev/random).
 */
void
preempt(void)
{
	if(up == nil || up->kp || runq[m->machno].bits >> (up->pri + 1) == 0)
		return;
	if(cycles() - m->runstart >= cyclefreq / 1000)
		m->needsched = 1;
}

/* processes that have been ready a second, and not run, get back the priority they started with */
static void
age(void)
{
	Schedq *q;
	Proc *p, *prev, *next;

	q = &runq[m->machno];
	if(q->n == 0)
		return;
	ilock(&q->l);
	for(int pri = 0; pri < Npri; pri++){
		prev = nil;
		for(p = q->head[pri]; p != nil; p = next){
			next = p->rnext;
			if(p->basepri <= pri || ticks - p->readyat < HZ){
				prev = p;
				continue;
			}
			unqueue(q, pri, p, prev);
			p->pri = p->basepri;
			p->rnext = nil;
			if(q->tail[p->pri] != nil)
				q->tail[p->pri]->rnext = p;
			else
				q->head[p->pri] = p;
			q->tail[p->pri] = p;
			q->bits |= 1U << p->pri;
			q->n++;
		}
	}
	iunlock(&q->l);
}

/* the clock's tick on this CPU, at interrupt level */
void
schedtick(void)
{
	if(m->ticks % HZ == 0)
		age();
	if(up == nil || up->kp)
		return;
	/*
	 * Two ticks since it last waited, so a whole slice between them. By
	 * ticks and not cycles, which count on while a virtual machine's CPU
	 * is taken away.
	 */
	if(++up->ranticks >= 2 && up->pri > Primin && up->pri <= up->basepri){
		up->ranticks = 0;
		up->pri--;
	}
	preempt();
	/* one as good, once this one has had half a slice: the tick may have come soon after it began */
	if(runq[m->machno].bits >> up->pri != 0 && cycles() - m->runstart >= cyclefreq / (2*HZ))
		m->needsched = 1;	/* acted on in uret */
}

/*
 * Wait, halted, for a process to run. The CPU says it's idle and then
 * looks once more at its queue, where ready puts a process and then looks
 * who's idle, so one of them sees the other. Interrupts are off between
 * looking and halting, and archidle turns them on as it halts, so one that
 * came in between isn't slept through. A tick wakes it at the latest, to
 * look at the other CPUs' queues.
 */
static Proc*
runproc(void)
{
	Proc *p;
	u64 bit;
	int me;

	me = m->machno;
	bit = 1ULL << me;
	for(;;){
		if((p = take(me)) != nil || (p = steal()) != nil)
			return p;
		__atomic_fetch_or(&idlecpus, bit, __ATOMIC_SEQ_CST);
		if(__atomic_load_n(&runq[me].n, __ATOMIC_SEQ_CST) > 0)
			archpause();		/* look again: one may be on its way off another CPU */
		else if(consdue && !conspainting){
			/* the console's paint (cons.c), with interrupts on; then look again */
			spllo();
			consflush(Cpaint);
		}else
			archidle();
		splhi();
		__atomic_fetch_and(&idlecpus, ~bit, __ATOMIC_SEQ_CST);
	}
}

/*
 * This CPU's scheduler. Called once on each, with interrupts off, on the
 * stack it is to keep; then every process that gives up this CPU comes
 * back here, through m->sched, with interrupts off. It may have been
 * readied already, so once p->mach is nil it may be running on another
 * CPU, or gone: nothing of it is looked at after.
 */
void
schedinit(void)
{
	Proc *p;
	int wired, big;

	splhi();
	setlabel(&m->sched);
	p = up;
	if(p != nil){
		if(m->nilock != 0)
			panic("sched: %s holds %d locks", p->name, m->nilock);
		m->proc = nil;
		mmuswitch(nil);		/* p's page tables may go with it */
		wired = p->wired;
		big = p->big;
		switch(p->state){
		case Running:
			fpusave(p->fpstate);
			__atomic_store_n(&p->mach, nil, __ATOMIC_RELEASE);
			ready(p);
			break;
		case Moribund:
			p->state = Dead;
			p->mach = nil;
			procfree(p);
			break;
		default:
			fpusave(p->fpstate);
			__atomic_store_n(&p->mach, nil, __ATOMIC_RELEASE);
			if(wired >= 0 && wired != m->machno)
				archresched(wired);	/* it may be there already, passed over for being here */
			break;
		}
		if(big)
			bigrelease();
	}
	p = runproc();
	if(p->big){
		spllo();		/* it may be a while; nothing's running here yet, as when idle */
		bigacquire();
		splhi();
	}
	p->state = Running;
	p->lastcpu = m->machno;
	m->proc = p;
	m->cs++;
	m->needsched = 0;
	m->runstart = cycles();
	mmuswitch(p);
	if(!p->kp)
		fpurestore(p->fpstate);
	gotolabel(&p->sched);
}

/*
 * Leave this CPU for the scheduler. A process still Running is put back
 * on its queue, behind the others of its priority; one in any other state
 * has arranged for something to ready() it, or is finished.
 */
void
sched(void)
{
	int s;

	if(up == nil)
		panic("sched with no process");
	s = splhi();
	if(setlabel(&up->sched) == 0)
		gotolabel(&m->sched);
	splx(s);
}

/* let any process that's ready here run before carrying on */
void
yield(void)
{
	if(anyready())
		sched();
}

int
anyready(void)
{
	return __atomic_load_n(&runq[m->machno].n, __ATOMIC_RELAXED) > 0;
}
