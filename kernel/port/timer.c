#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * Time (docs/kernel.md, "Time"). The architecture has a counter it has
 * calibrated (archns) and an interrupt HZ times a second (tick). The time
 * of day is that counter plus what the real-time clock said once, at boot.
 *
 * Timers (tsleep's timeouts, alarms) are in a list a CPU, that of the CPU
 * that set them, sorted by when they're due, which that CPU's tick runs.
 * So they're as late as a tick at most: 10 ms.
 */

u64 ticks;

typedef struct Timerq Timerq;
struct Timerq {
	Lock	l;
	Timer	*head;
	Timer	*running;	/* its f is being called */
} __attribute__((aligned(64)));
static Timerq timerq[Maxmach];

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

void
timerdel(Timer *t)
{
	Timerq *q;
	Timer **l;
	int running;

	q = &timerq[t->cpu];
	ilock(&q->l);
	if(t->queued){
		for(l = &q->head; *l != nil; l = &(*l)->next)
			if(*l == t){
				*l = t->next;
				break;
			}
		t->queued = 0;
	}
	running = q->running == t;
	iunlock(&q->l);
	/* on this CPU it can only be f itself calling */
	while(running && t->cpu != m->machno && __atomic_load_n(&q->running, __ATOMIC_ACQUIRE) == t){
		tlbpoll();
		archpause();
	}
}

void
timeradd(Timer *t)
{
	Timerq *q;
	Timer **l;

	timerdel(t);
	q = &timerq[m->machno];
	ilock(&q->l);
	t->cpu = m->machno;
	for(l = &q->head; *l != nil && (*l)->when <= t->when; l = &(*l)->next)
		;
	t->next = *l;
	*l = t;
	t->queued = 1;
	iunlock(&q->l);
}

/* call this CPU's timers that are due: each is off the list, and the lock not held, while it runs */
static void
timersrun(void)
{
	Timerq *q;
	Timer *t;
	u64 now;

	q = &timerq[m->machno];
	if(q->head == nil)
		return;		/* most ticks: don't read the clock for nothing */
	now = archns();
	for(;;){
		ilock(&q->l);
		t = q->head;
		if(t == nil || t->when > now){
			iunlock(&q->l);
			return;
		}
		q->head = t->next;
		t->queued = 0;
		q->running = t;
		iunlock(&q->l);
		t->f(t->arg);
		__atomic_store_n(&q->running, nil, __ATOMIC_RELEASE);
	}
}

/* the clock interrupt, HZ times a second on every CPU; u is what it interrupted */
void
tick(Ureg *u)
{
	if(m->machno == 0)
		ticks++;
	m->ticks++;
	if(up != nil){
		up->cputicks++;
		if(uregkernel(u))
			up->kticks++;
		m->uretdue = 1;
	}else
		m->idle++;
	proftick(u);
	schedtick();
	timersrun();
	if(m->machno == 0)
		consflush(Ctick);
}
