#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

/*
 * The other CPUs (docs/kernel.md, "Many CPUs"): starting them, and what
 * CPUs ask of each other by interrupt (IPIs). The loader has started each
 * and left it spinning (boot-limine.c); it is sent to cpustart, which gives
 * it the kernel's page tables, its own descriptors and stack, its local
 * APIC and tick, and then the scheduler.
 *
 * CPUs are numbered as they start, the first 0: machs[n] is CPU n's Mach.
 */

enum {
	Startwait = 1000000000,		/* nanoseconds for one to say it has started */
};

typedef struct Ipi Ipi;
struct Ipi {
	u32	id;		/* its APIC's */
	u32	want;		/* TLB flushes asked of it */
	u32	done;		/* as many of those as it has done: it and want only grow, and may wrap */
} __attribute__((aligned(64)));
static Ipi ipi[Maxmach];

int stopping;			/* an NMI is archstop's */

/* all that's wanted is the interrupt: uret looks at what's due, and runproc for something to run */
static void
reschedintr(Ureg *u, void *arg)
{
	USED(u);
	USED(arg);
	preempt();
}

static void
tlbintr(Ureg *u, void *arg)
{
	USED(u);
	USED(arg);
	tlbpoll();
}

void
archresched(int cpu)
{
	lapicipi(ipi[cpu].id, Ipifixed | Vresched);
}

void
tlbpoll(void)
{
	Ipi *me;
	u32 want;
	int s;

	me = &ipi[m->machno];
	if(__atomic_load_n(&me->want, __ATOMIC_ACQUIRE) == me->done)
		return;
	s = splhi();		/* the interrupt that asks the same must not land in the middle */
	want = __atomic_load_n(&me->want, __ATOMIC_ACQUIRE);
	mmushot();
	__atomic_store_n(&me->done, want, __ATOMIC_RELEASE);
	splx(s);
}

/*
 * Ask each, then wait for each: one that has its interrupts off is spinning
 * for a lock, the big one (where it polls) or another, whose holder is
 * not waiting for anybody. This CPU may be asked the same meanwhile.
 */
void
tlbshoot(u64 cpus)
{
	u32 want[Maxmach];
	int me, i;
	u64 start, set;

	if(m->nilock != 0)
		panic("tlbshoot: with a lock held");
	me = m->machno;
	if(cpus & 1ULL<<me)
		putcr3(getcr3());
	cpus &= onlinecpus & ~(1ULL<<me);
	if(cpus == 0 || stopping)
		return;
	m->tlbs++;
	for(set = cpus; set != 0; set &= set - 1){
		i = __builtin_ctzll(set);
		want[i] = __atomic_add_fetch(&ipi[i].want, 1, __ATOMIC_SEQ_CST);
		lapicipi(ipi[i].id, Ipifixed | Vtlb);
	}
	start = cycles();
	for(set = cpus; set != 0; set &= set - 1){
		i = __builtin_ctzll(set);
		while((s32)(__atomic_load_n(&ipi[i].done, __ATOMIC_ACQUIRE) - want[i]) < 0){
			tlbpoll();
			pause();
			if(cycles() - start > cyclefreq * 30)
				panic("tlbshoot: cpu %d doesn't answer", i);
		}
	}
}

u64
archcpuid(int i)
{
	return ipi[i].id;
}

Mach*
machbyapic(u32 id)
{
	for(int i = 0; i < ncpu; i++)
		if(ipi[i].id == id)
			return machs[i];
	return nil;
}

/* a moment for them to stop in, by a counter that works whatever state the clock is in */
void
archstop(void)
{
	u64 start;

	if(machs[0] == nil || ncpu <= 1 || __atomic_exchange_n(&stopping, 1, __ATOMIC_SEQ_CST))
		return;
	for(int i = 0; i < ncpu; i++)
		if(i != m->machno)
			lapicipi(ipi[i].id, Ipinmi);
	start = rdtsc();
	while(rdtsc() - start < cyclefreq / 50)
		pause();
}

void
archstopped(void)
{
	if(machs[0] == nil)
		return;
	for(int i = 0; i < ncpu; i++)
		if(i != m->machno)
			trapstopped(i);
}

/* the first CPU's part, once it has an APIC */
void
smpinit(void)
{
	ipi[0].id = lapicid();
	if(vectorenable(Vresched, reschedintr, nil, "resched") < 0 || vectorenable(Vtlb, tlbintr, nil, "tlb") < 0)
		panic("no memory for the CPUs' interrupts");
}

/* a new CPU, on its own stack */
static void
cpumain(void)
{
	mtrrcpuinit();
	if(lapicinit() < 0)
		archhalt();
	ipi[m->machno].id = lapicid();
	tscwarp(1);
	clockcpuinit();
	__atomic_store_n(&machs[m->machno], m, __ATOMIC_RELEASE);
	__atomic_fetch_or(&onlinecpus, 1ULL << m->machno, __ATOMIC_SEQ_CST);
	__atomic_add_fetch(&ncpu, 1, __ATOMIC_SEQ_CST);	/* archcpus goes on from here */
	schedinit();
}

/* on the loader's stack and tables */
static void
cpustart(void *arg)
{
	Mach *mp;

	mp = arg;
	mmucpuinit();
	cpuinit(mp);
	archstack(mp->stack, cpumain);
}

static void
cpupark(void *arg)
{
	USED(arg);
	archhalt();
}

/*
 * One at a time, so that each is numbered in turn and the TSCs are compared
 * two at a time. One that doesn't come is left: it may yet, so its memory
 * stays and its number isn't used again, and no more are started.
 */
void
archcpus(int max)
{
	Cpuinfo *c;
	Mach *mp;
	u64 t;
	int n;

	for(c = bootinfo->cpus; c < bootinfo->cpus + bootinfo->ncpus; c++){
		if(c->how == nil || c->id == ipi[0].id)
			continue;
		n = ncpu;
		mp = nil;
		if(n < max){
			mp = malloc(sizeof *mp);
			if(mp != nil){
				mp->self = mp;
				mp->machno = n;
				mp->arch = malloc(cpusize);
				mp->stack = stackalloc();
			}
			if(mp == nil || mp->arch == nil || mp->stack == nil){
				print("torch: cpu: no memory for another\n");
				max = n;
			}
		}
		if(n >= max){
			bootcpustart(c, cpupark, nil);
			continue;
		}
		bootcpustart(c, cpustart, mp);
		tscwarp(0);
		t = archns();
		while(__atomic_load_n(&ncpu, __ATOMIC_ACQUIRE) == n && archns() - t < Startwait)
			pause();
		mtrrsay(n);
		if(ncpu == n){
			print("torch: cpu: the one with apic id %llu didn't start\n", c->id);
			max = n;
		}
	}
}
