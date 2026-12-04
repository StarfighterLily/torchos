#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "fns.h"

/*
 * The PL031 real-time clock (ARM DDI 0224, "PrimeCell Real Time Clock"),
 * as QEMU's virt machine has: RTCDR, its first register, counts seconds,
 * which firmware has set to the time since 1970. Read once, at boot.
 */

enum {
	Rtcdr	= 0x000,
};

vlong
pl031read(void)
{
	u64 pa, size;
	u32 *r;
	int node;

	node = dtfind("arm,pl031", -1);
	if(node < 0 || dtreg(node, 0, &pa, &size) < 0)
		return 0;
	r = vmap(pa, PGSIZE);
	if(r == nil)
		return 0;
	return *(volatile u32*)((uchar*)r + Rtcdr);
}
