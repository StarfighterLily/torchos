#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

/*
 * The local APIC: each CPU's own interrupt controller, and its timer.
 * Intel SDM volume 3, chapter 11 ("Advanced Programmable Interrupt
 * Controller"); register offsets are table 11-1's.
 *
 * Its registers are in memory at the address the MADT gives (xAPIC), or,
 * where the firmware has already switched the CPU to x2APIC mode, they are
 * MSRs 0x800 + offset/16 (11.12.1.2) and the memory is gone. Both are
 * handled; Torch doesn't make the switch itself yet.
 *
 * apicinit is the machine's and the first CPU's; the others each set up
 * their own (lapicinit) as they start.
 */

enum {
	Apicbase = 0x1b,	/* the MSR saying where the APIC is and how it's switched on */
	Baseen	= 1<<11,
	Basex2	= 1<<10,
	X2msr	= 0x800,

	Id	= 0x020,
	Ver	= 0x030,
	Tpr	= 0x080,	/* task priority: 0 lets every interrupt in */
	Eoi	= 0x0b0,
	Svr	= 0x0f0,	/* spurious vector, and bit 8: the APIC is on */
	Icrlo	= 0x300,	/* interrupt command: what to send; writing it sends (11.6.1) */
	Icrhi	= 0x310,	/* to whom */
	Lvttimer = 0x320,
	Lvtlint0 = 0x350,
	Lvtlint1 = 0x360,
	Lvterror = 0x370,
	Timerinit = 0x380,
	Timercur = 0x390,
	Timerdiv = 0x3e0,

	Svron	= 1<<8,
	Icrassert = 1<<14,
	Icrbusy	= 1<<12,	/* the last hasn't been sent yet */
	X2icr	= 0x830,	/* x2APIC: both halves in one MSR */
	Lvtmask	= 1<<16,
	Lvtnmi	= 4<<8,		/* deliver as an NMI */
	Periodic = 1<<17,
	Div16	= 0x3,		/* the timer counts the bus clock divided by 16 */

	Cpuidapic = 1<<9,	/* cpuid 1, edx */
};

static void *lapic;	/* nil in x2APIC mode */
static int x2;

static u32
apicr(int reg)
{
	if(x2)
		return rdmsr(X2msr + (reg >> 4));
	return mmio32(lapic, reg);
}

static void
apicw(int reg, u32 v)
{
	if(x2)
		wrmsr(X2msr + (reg >> 4), v);
	else
		mmiow32(lapic, reg, v);
}

u32
lapicid(void)
{
	/* eight bits at the top of the register in an xAPIC, all 32 in an x2APIC */
	return x2 ? apicr(Id) : apicr(Id) >> 24;
}

void
lapiceoi(void)
{
	apicw(Eoi, 0);
}

void
lapictimerstart(void)
{
	apicw(Timerdiv, Div16);
	apicw(Lvttimer, Lvtmask);
	apicw(Timerinit, 0xffffffff);
}

u32
lapictimerstop(void)
{
	u32 n;

	n = 0xffffffff - apicr(Timercur);
	apicw(Timerinit, 0);
	return n;
}

void
lapictimerhz(u32 count)
{
	apicw(Timerdiv, Div16);
	apicw(Lvttimer, Periodic | Vtimer);
	apicw(Timerinit, count);
}

void
apicinit(void)
{
	u32 ax, bx, cx, dx;
	u64 base;

	cpuid(1, 0, &ax, &bx, &cx, &dx);
	if(!(dx & Cpuidapic))
		panic("this CPU has no local APIC");

	/*
	 * The 8259 interrupt controllers of the PC AT are still there, or
	 * imitated. Initialise them (so they are in a known state, with
	 * vectors that aren't the CPU's exceptions), then mask every input:
	 * the IOAPIC takes their place. ICW1 to ICW4, as in the 8259A data
	 * sheet: start, vector base, how the two are cascaded, 8086 mode.
	 */
	outb(0x20, 0x11);
	outb(0xa0, 0x11);
	outb(0x21, Vpic);
	outb(0xa1, Vpic + 8);
	outb(0x21, 1<<2);
	outb(0xa1, 2);
	outb(0x21, 0x01);
	outb(0xa1, 0x01);
	outb(0x21, 0xff);
	outb(0xa1, 0xff);

	base = rdmsr(Apicbase);
	x2 = (base & Basex2) != 0;
	if(!x2){
		/* the MSR has the last word on where it is; the MADT's answer is the same unless something moved it */
		lapic = vmap(base & 0x000ffffffffff000ULL, PGSIZE);
		if(lapic == nil)
			panic("no memory to map the local APIC");
	}
	lapicinit();
	print("torch: apic %u%s version %#x\n", lapicid(), x2 ? " x2" : "", apicr(Ver) & 0xff);
}

/*
 * This CPU's own. Firmware switches every CPU's to x2APIC mode or none: one
 * that isn't in it when the first is, is put there; but out of it there's
 * no direct way (11.12.5), and a CPU found like that isn't used.
 */
int
lapicinit(void)
{
	u64 base;

	base = rdmsr(Apicbase);
	if(!x2 && (base & Basex2))
		return -1;
	wrmsr(Apicbase, base | Baseen);
	if(x2)
		wrmsr(Apicbase, base | Baseen | Basex2);
	apicw(Tpr, 0);
	apicw(Lvtlint0, Lvtmask);	/* the 8259s' way in */
	apicw(Lvtlint1, Lvtnmi);	/* where PCs wire the NMI */
	apicw(Lvterror, Lvtmask);
	apicw(Lvttimer, Lvtmask);
	apicw(Svr, Svron | Vspurious);
	return 0;
}

/* an interrupt to the CPU whose APIC id that is (11.6.1; x2APIC, 11.12.9) */
void
lapicipi(u32 id, u32 what)
{
	int s;

	/* what this CPU has written must be seen by one that takes it: an xAPIC's write orders itself, an MSR's doesn't */
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	s = splhi();
	if(x2)
		wrmsr(X2icr, (u64)id << 32 | Icrassert | what);
	else{
		for(int i = 0; i < 1000000 && (apicr(Icrlo) & Icrbusy); i++)
			pause();
		apicw(Icrhi, id << 24);
		apicw(Icrlo, Icrassert | what);
	}
	splx(s);
}
