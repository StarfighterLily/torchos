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
 * Sixteen priorities, each a first-in first-out queue; the highest that
 * isn't empty runs. One queue for the machine so far: per-CPU queues and
 * balancing come with the other CPUs (N6).
 *
 * A process is only taken off the CPU when it asks (sched, sleep, a
 * QLock, its end), or at the end of its slice (a tick, 10 ms) on the way
 * back to user mode if another is ready: so a kernel process runs until
 * it waits. Priorities don't move yet.
 */

static struct {
	Lock	l;
	Proc	*head[Npri];
	Proc	*tail[Npri];
	int	n;
} runq;

void procfree(Proc*);

void
ready(Proc *p)
{
	int pri;

	pri = p->pri;
	ilock(&runq.l);
	p->state = Ready;
	p->rnext = nil;
	if(runq.tail[pri] != nil)
		runq.tail[pri]->rnext = p;
	else
		runq.head[pri] = p;
	runq.tail[pri] = p;
	runq.n++;
	iunlock(&runq.l);
}

/*
 * The next process to run, highest priority first. One still on a CPU
 * (readied by a wakeup on another before the one it was sleeping on got
 * off its stack) is left until it's off: none can be, until N6.
 */
static Proc*
dequeue(void)
{
	Proc *p, **l, *prev;

	ilock(&runq.l);
	for(int pri = Npri-1; pri >= 0 && runq.n > 0; pri--){
		prev = nil;
		for(l = &runq.head[pri]; (p = *l) != nil; l = &p->rnext){
			if(p->mach != nil){
				prev = p;
				continue;
			}
			*l = p->rnext;
			if(runq.tail[pri] == p)
				runq.tail[pri] = prev;
			runq.n--;
			iunlock(&runq.l);
			return p;
		}
	}
	iunlock(&runq.l);
	return nil;
}

/*
 * Wait, halted, for a process to run. Interrupts are off between looking
 * and halting, and archidle turns them on as it halts, so a wakeup by an
 * interrupt handler can't come in between and be slept through.
 */
static Proc*
runproc(void)
{
	Proc *p;

	for(;;){
		p = dequeue();
		if(p != nil)
			return p;
		if(consdue){
			/* the console's paint (cons.c), with interrupts on; then look again */
			spllo();
			consflush(Cpaint);
			splhi();
			continue;
		}
		archidle();
		splhi();
	}
}

/*
 * This CPU's scheduler. Called once by main, with interrupts off, on the
 * stack it is to keep; then every process that gives up this CPU comes
 * back here, through m->sched, with interrupts off.
 */
void
schedinit(void)
{
	Proc *p;

	splhi();
	setlabel(&m->sched);
	p = up;
	if(p != nil){
		m->proc = nil;
		p->mach = nil;
		switch(p->state){
		case Running:
			ready(p);
			break;
		case Moribund:
			p->state = Dead;
			procfree(p);
			break;
		}
	}
	p = runproc();
	p->state = Running;
	p->mach = m;
	m->proc = p;
	m->cs++;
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
	if(!up->kp)
		fpusave(up->fpstate);
	if(setlabel(&up->sched) == 0)
		gotolabel(&m->sched);
	splx(s);
}

/* let any process that's ready run before carrying on */
void
yield(void)
{
	if(runq.n > 0)
		sched();
}

int
anyready(void)
{
	return runq.n > 0;
}
