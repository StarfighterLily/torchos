#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "fns.h"

/*
 * The other CPUs (docs/kernel.md, "Many CPUs"), as x86-64's smp.c: the
 * loader has started each and left it spinning (boot-limine.c), and it's
 * sent to cpustart, which gives it the kernel's tables, its vectors, its
 * GIC interface and timer, and then the scheduler. What CPUs ask of each
 * other goes by the GIC's software-generated interrupts.
 *
 * ARM has no NMI, so archstop's interrupt reaches only a CPU whose
 * interrupts are on; one spinning with them off isn't stopped, and says so.
 */

enum {
	Startwait = 1000000000,
};

typedef struct Ipi Ipi;
struct Ipi {
	u32	want;
	u32	done;
} __attribute__((aligned(64)));
static Ipi ipi[Maxmach];

int stopping;

void stopintr(Ureg*, void*);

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
	gicsgi(cpu, Sgiresched);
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
	s = splhi();
	want = __atomic_load_n(&me->want, __ATOMIC_ACQUIRE);
	mmushot();
	__atomic_store_n(&me->done, want, __ATOMIC_RELEASE);
	splx(s);
}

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
		mmushot();
	cpus &= onlinecpus & ~(1ULL<<me);
	if(cpus == 0 || stopping)
		return;
	m->tlbs++;
	for(set = cpus; set != 0; set &= set - 1){
		i = __builtin_ctzll(set);
		want[i] = __atomic_add_fetch(&ipi[i].want, 1, __ATOMIC_SEQ_CST);
		gicsgi(i, Sgitlb);
	}
	start = cycles();
	for(set = cpus; set != 0; set &= set - 1){
		i = __builtin_ctzll(set);
		while((s32)(__atomic_load_n(&ipi[i].done, __ATOMIC_ACQUIRE) - want[i]) < 0){
			tlbpoll();
			archpause();
			if(cycles() - start > cyclefreq * 30)
				panic("tlbshoot: cpu %d doesn't answer", i);
		}
	}
}

void
archstop(void)
{
	u64 start;

	if(machs[0] == nil || ncpu <= 1 || __atomic_exchange_n(&stopping, 1, __ATOMIC_SEQ_CST))
		return;
	for(int i = 0; i < ncpu; i++)
		if(i != m->machno)
			gicsgi(i, Sgistop);
	start = cycles();
	while(cycles() - start < cyclefreq / 50)
		archpause();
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

void
smpinit(void)
{
	if(vectorenable(Sgiresched, reschedintr, nil, "resched") < 0 || vectorenable(Sgitlb, tlbintr, nil, "tlb") < 0
	|| vectorenable(Sgistop, stopintr, nil, "stop") < 0)
		panic("no memory for the CPUs' interrupts");
}

static void
cpumain(void)
{
	if(gicsetaff(m->machno, mpidr()) < 0)
		archhalt();		/* it can't be sent SGIs: it isn't counted, and archcpus says so */
	giccpuinit();
	clockcpuinit();
	__atomic_store_n(&machs[m->machno], m, __ATOMIC_RELEASE);
	__atomic_fetch_or(&onlinecpus, 1ULL << m->machno, __ATOMIC_SEQ_CST);
	__atomic_add_fetch(&ncpu, 1, __ATOMIC_SEQ_CST);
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

void (*bootcpustart)(Cpuinfo*, void (*)(void*), void*);

void
archcpus(int max)
{
	Cpuinfo *c;
	Mach *mp;
	u64 t;
	int n;

	for(c = bootinfo->cpus; c < bootinfo->cpus + bootinfo->ncpus; c++){
		if(c->how == nil)
			continue;
		n = ncpu;
		mp = nil;
		if(n < max){
			mp = malloc(sizeof *mp);
			if(mp != nil){
				memset(mp, 0, sizeof *mp);
				mp->self = mp;
				mp->machno = n;
				mp->stack = stackalloc();
			}
			if(mp == nil || mp->stack == nil){
				print("torch: cpu: no memory for another\n");
				max = n;
			}
		}
		if(n >= max){
			bootcpustart(c, nil, nil);	/* parked, or left off */
			continue;
		}
		bootcpustart(c, cpustart, mp);
		t = archns();
		while(__atomic_load_n(&ncpu, __ATOMIC_ACQUIRE) == n && archns() - t < Startwait)
			archpause();
		if(ncpu == n){
			print("torch: cpu: the one with mpidr %#llx didn't start\n", c->id);
			max = n;
		}
	}
}
