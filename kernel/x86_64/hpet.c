#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

/*
 * The HPET, used only as a clock: a counter in memory that ticks at a rate
 * the device states itself, so nothing has to be calibrated to trust it.
 * Intel's IA-PC HPET Specification 1.0a, section 2.3 (the registers).
 * Its timers (interrupts) aren't used: the local APIC's does the tick.
 */

enum {
	Cap	= 0x000,	/* bits 32 up: the counter's period in femtoseconds; bit 13: it is 64 bits wide */
	Conf	= 0x010,
	Counter	= 0x0f0,

	Cap64	= 1<<13,
	Confon	= 1<<0,		/* the counter runs */
	Conflegacy = 1<<1,	/* its timers take over the PIT's and RTC's interrupt lines */

	Maxperiod = 100000000,	/* the specification's limit: 100 ns */
};

static void *hpet;
static u64 mult;	/* nanoseconds per count, times 2^32 */
static int wide;
static u64 high;	/* a 32-bit counter's wraps, counted here */
static u32 lastlow;
static Lock widelock;	/* high and lastlow */

/*
 * The counter, read 32 bits at a time: the specification allows a 64-bit
 * read, but not every HPET (or imitation of one) answers it properly, and
 * 32-bit reads work on all of them. The high half is read on both sides of
 * the low, until the low half didn't carry into it in between.
 */
static u64
count(void)
{
	u32 low, hi, hi2;
	u64 v;

	if(wide){
		hi = mmio32(hpet, Counter + 4);
		for(;;){
			low = mmio32(hpet, Counter);
			hi2 = mmio32(hpet, Counter + 4);
			if(hi2 == hi)
				return (u64)hi << 32 | low;
			hi = hi2;
		}
	}
	/* 32 bits wrap in about seven minutes at 10 MHz; the tick reads this far more often than that */
	ilock(&widelock);
	low = mmio32(hpet, Counter);
	if(low < lastlow)
		high += 1ULL << 32;
	lastlow = low;
	v = high | low;
	iunlock(&widelock);
	return v;
}

u64
hpetns(void)
{
	return (unsigned __int128)count() * mult >> 32;
}

int
hpetinit(void)
{
	u64 period, a, b;
	u32 cap;

	if(acpi.hpetpa == 0)
		return 0;
	hpet = vmap(acpi.hpetpa, PGSIZE);
	if(hpet == nil)
		return 0;
	cap = mmio32(hpet, Cap);
	period = mmio32(hpet, Cap + 4);
	if(period == 0 || period > Maxperiod){
		print("torch: hpet: a period of %llu fs can't be right\n", period);
		return 0;
	}
	wide = (cap & Cap64) != 0;
	mult = (period << 32) / 1000000;
	mmiow32(hpet, Conf, (mmio32(hpet, Conf) & ~Conflegacy) | Confon);
	/* one that doesn't count is no clock */
	a = count();
	for(int i = 0; i < 100000 && (b = count()) == a; i++)
		pause();
	if(b == a){
		print("torch: hpet: the counter doesn't move\n");
		return 0;
	}
	return 1;
}
