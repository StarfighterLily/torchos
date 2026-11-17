#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

/*
 * The PC's real-time clock: the battery-backed clock of the PC AT (a
 * Motorola MC146818, now a corner of the chipset), read once at boot for
 * the date. Registers and their formats are from the MC146818 data sheet:
 * an index port and a data port; seconds to year in registers 0 to 9,
 * status in 10 and 11. The year has two digits; the century is in a
 * register the FADT names, if any.
 *
 * It is taken to keep UTC. A PC that also runs Windows keeps local time
 * there: time zones are for later.
 */

enum {
	Index	= 0x70,		/* bit 7 here also switches the NMI off: left clear */
	Data	= 0x71,

	Sec	= 0,
	Min	= 2,
	Hour	= 4,
	Day	= 7,
	Month	= 8,
	Year	= 9,
	Stata	= 10,
	Statb	= 11,

	Updating = 1<<7,	/* Stata: the registers are changing */
	Binary	= 1<<2,		/* Statb: values are binary, not BCD */
	H24	= 1<<1,		/* Statb: hours are 0 to 23; otherwise 1 to 12, with bit 7 for PM */
	Pm	= 1<<7,
};

static int
cmos(int reg)
{
	outb(Index, reg);
	return inb(Data);
}

static void
readall(int *v)
{
	static uchar regs[] = {Sec, Min, Hour, Day, Month, Year};

	for(int i = 0; i < 1000000 && (cmos(Stata) & Updating); i++)
		pause();
	for(usize i = 0; i < nelem(regs); i++)
		v[i] = cmos(regs[i]);
	v[6] = acpi.century != 0 ? cmos(acpi.century) : 0;
}

static int
bcd(int v)
{
	return (v >> 4) * 10 + (v & 0xf);
}

vlong
archrtc(void)
{
	int a[7], b[7], statb, pm, y, mo, d;
	vlong era, yoe, doy, doe;

	/* the clock may tick between two registers: read until two readings agree */
	readall(a);
	for(int i = 0; i < 10; i++){
		memmove(b, a, sizeof a);
		readall(a);
		if(memcmp(a, b, sizeof a) == 0)
			break;
	}
	statb = cmos(Statb);
	pm = a[2] & Pm;
	a[2] &= ~Pm;
	if(!(statb & Binary))
		for(int i = 0; i < 7; i++)
			a[i] = bcd(a[i]);
	if(!(statb & H24))
		a[2] = a[2] % 12 + (pm ? 12 : 0);
	y = a[5] + 100 * (a[6] >= 19 && a[6] <= 99 ? a[6] : 20);
	mo = a[4];
	d = a[3];
	if(a[0] > 59 || a[1] > 59 || a[2] > 23 || d < 1 || d > 31 || mo < 1 || mo > 12 || y < 2020)
		return 0;	/* no clock, a flat battery, or a date before this was written */

	/* days since 1970 (Howard Hinnant's days_from_civil): years are counted from March, so a leap day is a year's last */
	y -= mo <= 2;
	era = y / 400;
	yoe = y - era*400;
	doy = (153 * (mo > 2 ? mo - 3 : mo + 9) + 2) / 5 + d - 1;
	doe = yoe*365 + yoe/4 - yoe/100 + doy;
	return ((era*146097 + doe - 719468) * 24 + a[2]) * 3600 + a[1] * 60 + a[0];
}
