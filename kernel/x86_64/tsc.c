#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

/*
 * The clock and the tick (docs/kernel.md, "Time").
 *
 * The CPU's cycle counter (TSC) and the local APIC's timer both count at
 * rates nothing states, so each is timed once, at boot, against something
 * whose rate is known: the HPET, or on a machine without one the PC's
 * original timer chip (the 8254 PIT, 1,193,182 Hz on every PC since the
 * first).
 *
 * The clock is then the TSC where it's fit to be one: where a real CPU
 * says it runs at a constant rate whatever the CPU is doing ("invariant
 * TSC") and the timing bore that out, or where there is nothing else.
 * Otherwise it's the HPET. clock=tsc or clock=hpet on the command line
 * chooses, for testing.
 */

enum {
	Window	= 10,			/* milliseconds in a calibration window */
	Rounds	= 7,			/* windows */

	Pithz	= 1193182,
	Pitch2	= 0x42,			/* channel 2's counter: the one whose gate and output a program can reach */
	Pitcmd	= 0x43,
	Pitmode	= 0xb0,			/* channel 2, low byte then high, mode 0: output goes high when the count runs out */
	Portb	= 0x61,			/* the PC's system control port B */
	Gate2	= 1<<0,			/* channel 2 counts while this is set */
	Speaker	= 1<<1,			/* channel 2's output reaches the speaker */
	Out2	= 1<<5,			/* channel 2's output, to read */

	Invariant = 1<<8,		/* the TSC's rate never changes */
};

#define Hypervisor	0x80000000U	/* cpuid 1, ecx: this is a virtual machine */
#define Cpuidpower	0x80000007U	/* the cpuid leaf whose edx has Invariant */

static int usetsc;
u64 cyclefreq;		/* the TSC's rate, as calibrated: Tos.cyclefreq */
static u64 tschz;
static u64 tscmult;	/* nanoseconds per cycle, times 2^32 */
static u64 tsc0;
static u64 hpet0;
static u32 tickcount;	/* the APIC timer's, between ticks */
static int watched;	/* the TSC is checked against the HPET as it runs */

u64
archns(void)
{
	if(usetsc)
		return (unsigned __int128)(rdtsc() - tsc0) * tscmult >> 32;
	return hpetns() - hpet0;
}

/* start the PIT counting Window ms down; it counts from the last of these writes */
static void
pitstart(void)
{
	u32 n;

	n = Pithz * Window / 1000;
	outb(Portb, (inb(Portb) & ~Speaker) | Gate2);
	outb(Pitcmd, Pitmode);
	outb(Pitch2, n);
	outb(Pitch2, n >> 8);
}

/* wait for it; returns how long the count was in nanoseconds, or 0 if the PIT never said it was over */
static u64
pitwait(void)
{
	u64 start;

	start = rdtsc();
	while(!(inb(Portb) & Out2))
		if(rdtsc() - start > 1ULL << 33)	/* seconds on any CPU: there is no PIT */
			return 0;
	return (u64)(Pithz * Window / 1000) * 1000000000 / Pithz;
}

/*
 * Once a second, while the TSC is the clock and there is an HPET to hold
 * it against: if the two have come apart by more than a hundredth, the
 * TSC is not what it was calibrated as (a hypervisor's often isn't), and
 * the HPET takes over. Time never goes back: if the TSC had run ahead,
 * the HPET carries on from where the TSC had got to.
 */
static void
watchdog(void)
{
	u64 t, h, d;

	t = archns();
	h = hpetns() - hpet0;
	d = t > h ? t - h : h - t;
	if(d <= h / 100 + 1000000)
		return;
	if(t > h)
		hpet0 -= t - h;
	__atomic_store_n(&usetsc, 0, __ATOMIC_RELEASE);	/* with hpet0 as it should be, for the other CPUs */
	print("torch: clock: the tsc is %llu ms %s the hpet after %llu s: the hpet is the clock now\n",
		d / 1000000, t > h ? "ahead of" : "behind", h / 1000000000);
}

static void
clockintr(Ureg *u, void *arg)
{
	USED(arg);
	if(m->machno != 0)
		;		/* the first CPU looks after the clock */
	else if(!usetsc)
		hpetns();	/* a 32-bit HPET must be read more often than it wraps */
	else if(watched && ticks % HZ == 0)
		watchdog();
	tick(u);
}

/* time the TSC and the APIC timer over one window; 0 if there's nothing to time them against */
static int
measure(int hpet, u64 *tsc, u64 *apic)
{
	u64 t0, c0, c1, ns;
	u32 n;

	if(!hpet)
		pitstart();
	lapictimerstart();
	c0 = rdtsc();
	if(hpet){
		t0 = hpetns();
		while((ns = hpetns() - t0) < Window * 1000000)
			pause();
	}else
		ns = pitwait();
	c1 = rdtsc();
	n = lapictimerstop();
	if(ns < 1000)
		return 0;
	/* by the microsecond, so neither product can pass 64 bits */
	*tsc = (c1 - c0) * 1000000 / (ns / 1000);
	*apic = (u64)n * 1000000 / (ns / 1000);
	return 1;
}

/* the middle one of n rates */
static u64
median(u64 *v, int n)
{
	u64 t;

	for(int i = 1; i < n; i++)
		for(int j = i; j > 0 && v[j-1] > v[j]; j--){
			t = v[j];
			v[j] = v[j-1];
			v[j-1] = t;
		}
	return v[n/2];
}

void
clockinit(void)
{
	u32 ax, bx, cx, dx;
	u64 tsc[Rounds], apic[Rounds], apichz;
	int hpet, invariant, guest, steady;

	/*
	 * Several windows, and the middle rate of them. On real hardware
	 * they agree. In a virtual machine the CPU can be taken away
	 * mid-window while the reference runs on (the rate looks slow), or
	 * a counter that fell behind is hurried to catch up (it looks fast:
	 * VirtualBox's APIC timer has measured three times its rate).
	 */
	hpet = hpetinit();
	for(int i = 0; i < Rounds; i++)
		if(!measure(hpet, &tsc[i], &apic[i]))
			panic("no HPET and no PIT: nothing to time the clock against");
	tschz = median(tsc, Rounds);
	apichz = median(apic, Rounds);
	if(tschz < 1000000 || apichz < HZ * 16)
		panic("the clock can't be calibrated: tsc %llu Hz, apic timer %llu Hz", tschz, apichz);
	steady = tsc[Rounds-1] - tsc[0] <= tschz / 100;

	cpuid(1, 0, &ax, &bx, &cx, &dx);
	guest = (cx & Hypervisor) != 0;
	cpuid(0x80000000, 0, &ax, &bx, &cx, &dx);
	invariant = 0;
	if(ax >= Cpuidpower){
		cpuid(Cpuidpower, 0, &ax, &bx, &cx, &dx);
		invariant = (dx & Invariant) != 0;
	}
	/*
	 * In a virtual machine "invariant" is the hypervisor's claim, not the
	 * CPU's: VirtualBox makes it, and its TSC has been seen to run at a
	 * seventh of its calibrated rate while the guest was busy with port
	 * I/O. So there, and wherever the windows disagreed, the HPET is
	 * believed if there is one.
	 */
	usetsc = !hpet || (invariant && steady && !guest);
	watched = hpet;
	if(bootflag("clock", "tsc")){
		usetsc = 1;
		watched = 0;
	}
	if(bootflag("clock", "hpet") && hpet)
		usetsc = 0;
	tscmult = (1000000000ULL << 32) / tschz;
	cyclefreq = tschz;
	tsc0 = rdtsc();
	if(hpet)
		hpet0 = hpetns();
	print("torch: clock %s, timed by the %s: tsc %llu MHz%s%s%s, apic timer %llu Hz\n", usetsc ? "tsc" : "hpet",
		hpet ? "hpet" : "pit", tschz / 1000000, invariant ? " invariant" : "", steady ? "" : " unsteady",
		guest ? " in a virtual machine" : "", apichz);

	if(vectorenable(Vtimer, clockintr, nil, "clock") < 0)
		panic("no memory for the clock interrupt");
	tickcount = apichz / HZ;
	lapictimerhz(tickcount);
}

/* every CPU's timer counts the same clock */
void
clockcpuinit(void)
{
	lapictimerhz(tickcount);
}

/*
 * While the TSC is the clock, CPUs must agree what it says: a process that
 * moves mustn't see time go back. Both read theirs in turn, as fast as
 * they can, each looking for one that's behind what the other saw before
 * it. If there is, the HPET is the clock; on a machine without one the
 * difference is lived with.
 */
void
tscwarp(int which)
{
	static u32 here[2], key, warped;
	static u64 last;
	u64 t, start;

	if(!usetsc)
		return;
	if(which == 0){
		last = 0;
		warped = 0;
	}
	start = rdtsc();
	__atomic_store_n(&here[which], 1, __ATOMIC_SEQ_CST);
	while(!__atomic_load_n(&here[!which], __ATOMIC_SEQ_CST)){
		pause();
		if(rdtsc() - start > tschz)
			break;		/* a second: it isn't coming */
	}
	for(int i = 0; i < 2000; i++){
		while(__atomic_exchange_n(&key, 1, __ATOMIC_ACQUIRE))
			pause();
		t = rdtsc();
		if(t < last)
			warped++;
		else
			last = t;
		__atomic_store_n(&key, 0, __ATOMIC_RELEASE);
	}
	/* out together, so that neither finds the other's last word as its first */
	__atomic_store_n(&here[which], 0, __ATOMIC_SEQ_CST);
	while(__atomic_load_n(&here[!which], __ATOMIC_SEQ_CST) && rdtsc() - start < 2*tschz)
		pause();
	if(which != 0 || warped == 0)
		return;
	print("torch: clock: the CPUs' tscs differ%s\n", watched ? ": the hpet is the clock now" : "");
	if(watched){
		hpet0 = hpetns() - archns();
		__atomic_store_n(&usetsc, 0, __ATOMIC_RELEASE);
	}
}
