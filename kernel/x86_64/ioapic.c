#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

/*
 * The IOAPIC: where the machine's interrupt lines come in, each sent on as
 * a vector to a CPU's local APIC. Intel 82093AA data sheet, section 3:
 * two registers in memory, an index and a window onto the register it
 * names. Each input has a 64-bit redirection entry (3.2.4).
 *
 * The sixteen ISA lines (the keyboard, the serial port) are routed here by
 * the MADT, and those PCI's pins are wired to by AML's _PRT (aml.c), for
 * devices with no MSI, which goes to the local APIC directly.
 */

enum {
	Regsel	= 0x00,
	Win	= 0x10,

	Iover	= 0x01,		/* bits 16 to 23: the number of the last input */
	Redtbl	= 0x10,		/* input n's entry is registers Redtbl+2n (low half) and +2n+1 */

	Redlow	= 1<<13,	/* active low */
	Redlevel = 1<<15,	/* level triggered */
	Redmask	= 1<<16,

	/* MADT interrupt override flags (ACPI 6.5, table 5.26): two bits each, 3 meaning the unusual way */
	Polmask	= 3,
	Pollow	= 3,
	Trigmask = 3<<2,
	Triglevel = 3<<2,

	Defaultpa = 0xfec00000,	/* where a PC's first IOAPIC is when no table says */
};

static struct {
	void	*reg;
	u32	gsibase;
	int	n;		/* inputs */
} ioapic[Maxioapic];
static int nioapic;
static Lock iol;		/* a register's index and its window, together */

static u32
ior(int i, int reg)
{
	mmiow32(ioapic[i].reg, Regsel, reg);
	return mmio32(ioapic[i].reg, Win);
}

static void
iow(int i, int reg, u32 v)
{
	mmiow32(ioapic[i].reg, Regsel, reg);
	mmiow32(ioapic[i].reg, Win, v);
}

void
ioapicinit(void)
{
	if(acpi.nioapic == 0){
		acpi.ioapic[0].pa = Defaultpa;
		acpi.nioapic = 1;
	}
	for(int i = 0; i < acpi.nioapic; i++){
		ioapic[nioapic].reg = vmap(acpi.ioapic[i].pa, PGSIZE);
		if(ioapic[nioapic].reg == nil)
			panic("no memory to map an IOAPIC");
		ioapic[nioapic].gsibase = acpi.ioapic[i].gsibase;
		ioapic[nioapic].n = (ior(nioapic, Iover) >> 16 & 0xff) + 1;
		/* every input masked until a driver asks for it */
		for(int j = 0; j < ioapic[nioapic].n; j++){
			iow(nioapic, Redtbl + 2*j, Redmask);
			iow(nioapic, Redtbl + 2*j + 1, 0);
		}
		print("torch: ioapic at %#llx, lines %u to %u\n", acpi.ioapic[i].pa, ioapic[nioapic].gsibase,
			ioapic[nioapic].gsibase + ioapic[nioapic].n - 1);
		nioapic++;
	}
}

/* send ISA interrupt irq to this CPU as vector; -1 if no IOAPIC has its line */
int
ioapicenable(int irq, int vector)
{
	u16 flags;

	/* ISA's way is edge triggered, active high, unless the firmware's table says otherwise */
	flags = acpi.isa[irq].flags;
	return ioapicline(acpi.isa[irq].gsi, (flags & Trigmask) == Triglevel, (flags & Polmask) == Pollow, vector);
}

/* the line the ISA interrupt is, and how it's asserted, for ACPI's own: low and level unless the MADT says otherwise (ACPI 6.5, 5.2.9) */
u32
ioapicsci(int irq, int *level, int *low)
{
	u16 flags;

	*level = *low = 1;
	if(irq >= Nisa)
		return irq;
	flags = acpi.isa[irq].flags;
	if((flags & Trigmask) != 0)
		*level = (flags & Trigmask) == Triglevel;
	if((flags & Polmask) != 0)
		*low = (flags & Polmask) == Pollow;
	return acpi.isa[irq].gsi;
}

/* the IOAPIC that has the line, and which of its inputs it is in *n; -1 if none has */
static int
ioapicof(u32 gsi, int *n)
{
	for(int i = 0; i < nioapic; i++)
		if(gsi >= ioapic[i].gsibase && gsi < ioapic[i].gsibase + ioapic[i].n){
			*n = gsi - ioapic[i].gsibase;
			return i;
		}
	return -1;
}

/* send line gsi to this CPU as vector */
int
ioapicline(u32 gsi, int level, int low, int vector)
{
	int i, n;

	/* a redirection entry has eight bits for the CPU: more needs interrupt remapping, which isn't here */
	if(lapicid() > 0xff || (i = ioapicof(gsi, &n)) < 0)
		return -1;
	ilock(&iol);
	/* the destination, a local APIC id, is the top byte of the high half */
	iow(i, Redtbl + 2*n + 1, lapicid() << 24);
	iow(i, Redtbl + 2*n, vector | (low ? Redlow : 0) | (level ? Redlevel : 0));
	iunlock(&iol);
	return 0;
}

void
ioapicmask(u32 gsi)
{
	int i, n;

	if((i = ioapicof(gsi, &n)) < 0)
		return;
	ilock(&iol);
	iow(i, Redtbl + 2*n, ior(i, Redtbl + 2*n) | Redmask);
	iunlock(&iol);
}
