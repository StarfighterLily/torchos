#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

/*
 * PCI configuration space on a PC (docs/platforms.md, "PCI"): PCI Express's
 * memory-mapped window (ECAM) where the ACPI MCFG table gives one, else the
 * ports of the PCI Local Bus Specification 3.0's configuration mechanism #1
 * (3.2.2.3.2): a function's address written to 0xCF8, its register read or
 * written at 0xCFC. pci=legacy on the command line uses the ports anyway.
 * port/pci.c does the rest.
 *
 * ECAM gives each bus a megabyte, each function 4K of it (PCI Express Base
 * Specification 4.0, 7.2.2): a bus is mapped the first time a function on
 * it is touched, so a window for 256 buses costs page tables only for the
 * buses that are there. The ports reach only the first 256 bytes of a
 * function, and are two steps, so they take a lock.
 */

enum {
	Cfgaddr	= 0xcf8,
	Cfgdata	= 0xcfc,
	Cfgenable = 1u<<31,

	Busbytes = 1*MB,
};

static int useecam;
static uchar *ecambus[256];
static Lock cfglock;

/*
 * ECAM is read and written through eax, as Linux does: AMD's family 10h
 * to 15h reach their own northbridge's registers (bus 0, devices 0x18 to
 * 0x1f) through it only by instructions using eax (BIOS and Kernel
 * Developer's Guide for family 10h, 2.11 "Configuration Space").
 */
static u32
ecamr(uchar *p, int width)
{
	u32 v;

	switch(width){
	case 1:	__asm__ volatile("movzbl %1, %0" : "=a"(v) : "m"(*(volatile u8*)p)); break;
	case 2:	__asm__ volatile("movzwl %1, %0" : "=a"(v) : "m"(*(volatile u16*)p)); break;
	default:	__asm__ volatile("movl %1, %0" : "=a"(v) : "m"(*(volatile u32*)p)); break;
	}
	return v;
}

static void
ecamw(uchar *p, int width, u32 v)
{
	switch(width){
	case 1:	__asm__ volatile("movb %%al, %0" : "=m"(*(volatile u8*)p) : "a"(v)); break;
	case 2:	__asm__ volatile("movw %%ax, %0" : "=m"(*(volatile u16*)p) : "a"(v)); break;
	default:	__asm__ volatile("movl %%eax, %0" : "=m"(*(volatile u32*)p) : "a"(v)); break;
	}
}

static int
pcihow(void)
{
	u32 old, v;

	/* a window that doesn't start at bus 0 can't be where the walk starts: firmware that odd gets the ports */
	if(acpi.ecam != 0 && acpi.busfirst == 0 && !bootflag("pci", "legacy")){
		useecam = 1;
		return 1;
	}
	/* mechanism #1 is there if the address register keeps what is written to it */
	ilock(&cfglock);
	old = inl(Cfgaddr);
	outl(Cfgaddr, Cfgenable);
	v = inl(Cfgaddr);
	outl(Cfgaddr, old);
	iunlock(&cfglock);
	return v == Cfgenable ? 0 : -1;
}

int
pciarchinit(void)
{
	int how;

	how = pcihow();
	amlinit();		/* AML looks at PCI's devices, and then drivers ask it which lines theirs are wired to */
	return how;
}

/* where bdf's registers are in ECAM, or nil if that bus isn't in the window or can't be mapped */
static uchar*
ecamfn(u32 bdf)
{
	int bus;

	bus = bdf >> 8;
	if(bus < acpi.busfirst || bus > acpi.buslast)
		return nil;
	if(ecambus[bus] == nil)		/* two CPUs may map one bus at once; one mapping is then wasted */
		ecambus[bus] = vmap(acpi.ecam + (u64)bus * Busbytes, Busbytes);
	if(ecambus[bus] == nil)
		return nil;
	return ecambus[bus] + (bdf & 0xff) * 4096;
}

/* a register a function can have: width 1, 2 or 4, aligned to it, within the first n bytes */
static int
cfgok(int off, int width, int n)
{
	return (width == 1 || width == 2 || width == 4) && off >= 0 && off + width <= n && (off & (width-1)) == 0;
}

u32
pcicfgr(u32 bdf, int off, int width)
{
	uchar *p;
	u32 none, v;

	none = width >= 4 ? ~0u : (1u << 8*width) - 1;	/* what no function there reads as */
	if(useecam){
		p = ecamfn(bdf);
		if(p == nil || !cfgok(off, width, 4096))
			return none;
		return ecamr(p + off, width);
	}
	if(!cfgok(off, width, 256))
		return none;
	ilock(&cfglock);
	outl(Cfgaddr, Cfgenable | bdf << 8 | (off & 0xfc));
	switch(width){
	case 1:	v = inb(Cfgdata + (off & 3)); break;
	case 2:	v = inw(Cfgdata + (off & 2)); break;
	default:	v = inl(Cfgdata); break;
	}
	iunlock(&cfglock);
	return v;
}

void
pcicfgw(u32 bdf, int off, int width, u32 v)
{
	uchar *p;

	if(useecam){
		p = ecamfn(bdf);
		if(p != nil && cfgok(off, width, 4096))
			ecamw(p + off, width, v);
		return;
	}
	if(!cfgok(off, width, 256))
		return;
	ilock(&cfglock);
	outl(Cfgaddr, Cfgenable | bdf << 8 | (off & 0xfc));
	switch(width){
	case 1:	outb(Cfgdata + (off & 3), v); break;
	case 2:	outw(Cfgdata + (off & 2), v); break;
	default:	outl(Cfgdata, v); break;
	}
	iunlock(&cfglock);
}

/* the PC's firmware places every BAR: none for port/pci.c to fill */
int
pciwindow(int kind, u64 *base, u64 *size)
{
	USED(kind);
	USED(base);
	USED(size);
	return -1;
}
