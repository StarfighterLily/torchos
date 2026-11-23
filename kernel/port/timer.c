#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * Time (docs/kernel.md, "Time"). The architecture has a counter it has
 * calibrated (archns) and an interrupt HZ times a second (tick). The time
 * of day is that counter plus what the real-time clock said once, at boot.
 *
 * Timers (tsleep's timeouts, alarms) are a list sorted by when they're
 * due, which the tick runs. So they're as late as a tick at most: 10 ms.
 * One list for the machine until N6, when each CPU gets its own.
 */

u64 ticks;
static Timer *timers;
static Lock timerlock;

static vlong boot;	/* nanoseconds from 1970 to archns() == 0 */

void
timeinit(void)
{
	vlong s;
	char *from;

	s = archrtc();
	from = "the real-time clock";
	if(s == 0){
		s = bootinfo->boottime;
		from = "the loader";
	}
	boot = s * 1000000000LL - (vlong)archns();
	print("torch: time %lld from %s\n", s, from);
}

vlong
nsec(void)
{
	return boot + (vlong)archns();
}

void
settime(vlong sec)
{
	boot = sec * 1000000000LL - (vlong)archns();
}

static void
timerdel1(Timer *t)
{
	Timer **l;

	if(!t->queued)
		return;
	for(l = &timers; *l != nil; l = &(*l)->next)
		if(*l == t){
			*l = t->next;
			break;
		}
	t->queued = 0;
}

void
timeradd(Timer *t)
{
	Timer **l;

	ilock(&timerlock);
	timerdel1(t);
	for(l = &timers; *l != nil && (*l)->when <= t->when; l = &(*l)->next)
		;
	t->next = *l;
	*l = t;
	t->queued = 1;
	iunlock(&timerlock);
}

void
timerdel(Timer *t)
{
	ilock(&timerlock);
	timerdel1(t);
	iunlock(&timerlock);
}

/* call the timers that are due: each is off the list, and the lock not held, while it runs */
static void
timersrun(void)
{
	Timer *t;
	u64 now;

	if(timers == nil)
		return;		/* most ticks: don't read the clock for nothing */
	now = archns();
	for(;;){
		ilock(&timerlock);
		t = timers;
		if(t == nil || t->when > now){
			iunlock(&timerlock);
			return;
		}
		timers = t->next;
		t->queued = 0;
		iunlock(&timerlock);
		t->f(t->arg);
	}
}

/* the clock interrupt, HZ times a second on every CPU; u is what it interrupted */
void
tick(Ureg *u)
{
	ticks++;
	m->ticks++;
	if(up != nil){
		up->cputicks++;
		if(uregkernel(u))
			up->kticks++;
		if(!up->kp && anyready())
			m->needsched = 1;	/* acted on in uret */
	}else
		m->idle++;
	timersrun();
	if(m->machno == 0)
		consflush(Ctick);
}
