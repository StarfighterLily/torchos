#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * Time (docs/kernel.md, "Time"). The architecture has a counter it has
 * calibrated (archns) and an interrupt HZ times a second (tick). The time
 * of day is that counter plus what the real-time clock said once, at boot.
 *
 * Timers (sleep's timeouts, alarms) hang off the tick from N3, when there
 * are processes to wake.
 */

u64 ticks;
u64 nintr;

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

/* the clock interrupt, HZ times a second on every CPU; u is what it interrupted */
void
tick(Ureg *u)
{
	USED(u);
	ticks++;
}
