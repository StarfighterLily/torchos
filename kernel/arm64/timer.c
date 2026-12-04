#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "fns.h"

/*
 * Time on AArch64 (docs/kernel.md, "Time"): the generic timer (ARM ARM
 * D11). Its counter, CNTVCT_EL0, runs at CNTFRQ_EL0 and is the same on
 * every CPU, so it's the clock with no calibrating or comparing; each CPU's
 * virtual timer interrupts when the counter passes CNTV_CVAL_EL0, which
 * is the tick, set again a period on each time. Its interrupt is a PPI the
 * device tree names (the third of the timer's: secure, non-secure, virtual,
 * hypervisor).
 */

enum {
	Cntvenable = 1<<0,	/* CNTV_CTL_EL0 */
	Cntvimask = 1<<1,
};

static u64 start;
static u64 period;
static int timerid = 27;	/* the virtual timer's PPI, unless the device tree says otherwise */

u64
archns(void)
{
	u64 d;

	d = cycles() - start;
	return d / cyclefreq * 1000000000ULL + d % cyclefreq * 1000000000ULL / cyclefreq;
}

static void
clockintr(Ureg *u, void *arg)
{
	u64 next, now;

	USED(arg);
	now = cycles();
	next = sysrd(cntv_cval_el0) + period;
	if((s64)(next - now) <= 0)
		next = now + period;	/* behind by more than a tick: no catching up */
	syswr(cntv_cval_el0, next);
	isb();
	tick(u);
}

void
clockcpuinit(void)
{
	if(gicenable(timerid, 1, m->machno) < 0)
		panic("clock: the timer's interrupt %d can't be had", timerid);
	syswr(cntv_cval_el0, cycles() + period);
	syswr(cntv_ctl_el0, Cntvenable);
	isb();
}

void
clockinit(void)
{
	int node, id, level;

	if(cyclefreq == 0)
		cyclefreq = sysrd(cntfrq_el0);
	node = dtfind("arm,armv8-timer", -1);
	if(node < 0)
		node = dtfind("arm,armv7-timer", -1);
	if(node >= 0){
		if(cyclefreq == 0)
			cyclefreq = dtpropu32(node, "clock-frequency", 0);
		if((id = dtintr(node, 2, &level)) >= 16)
			timerid = id;
	}
	if(cyclefreq == 0)
		panic("clock: the counter's frequency isn't known");
	start = cycles();
	period = cyclefreq / HZ;
	if(vectorenable(timerid, clockintr, nil, "clock") < 0)
		panic("clock: no memory for its handler");
	clockcpuinit();
	print("torch: clock: the generic timer at %llu Hz, interrupt %d\n", cyclefreq, timerid);
}

vlong
archrtc(void)
{
	return pl031read();
}
