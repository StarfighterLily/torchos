#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "io.h"

char archname[] = "x86_64";

/* the first megabyte is the firmware's and, at N6, where the other CPUs start in real mode */
uintptr archlowmem = 1*MB;

enum {
	/*
	 * QEMU's isa-debug-exit device (-device isa-debug-exit,iobase=0xf4,iosize=0x04):
	 * writing v ends QEMU with status (v<<1)|1. The harness expects
	 * Exitbase+0, which is status 33; a panic will use Exitbase+1 (35).
	 * On machines without the device the port is unused and the write does nothing.
	 */
	Debugexit	= 0xf4,
	Exitbase	= 0x10,

	/*
	 * The keyboard controller's command port: command 0xfe pulses the
	 * CPU's reset line (the PC AT's way to restart, kept by every chipset
	 * since). N2 uses ACPI's reset register where the FADT has one.
	 */
	Kbdcmd		= 0x64,
	Kbdreset	= 0xfe,
};

void trapinit(void);

void
archinit(void)
{
	trapinit();
}

void
archbreak(void)
{
	__asm__ volatile("int3");
}

void
archillegal(void)
{
	__asm__ volatile("ud2");
}

void
archidle(void)
{
	__asm__ volatile("sti; hlt");
}

noreturn void
archhalt(void)
{
	for(;;)
		__asm__ volatile("cli; hlt");
}

void
archexit(int code)
{
	outl(Debugexit, Exitbase + code);
	/*
	 * QEMU ends a moment after the write, not at it: without the wait
	 * the caller's next print sometimes gets its first bytes out.
	 */
	for(int i = 0; i < 1000000; i++)
		pause();
}

noreturn void
archreset(void)
{
	static struct { u16 limit; u64 base; } __attribute__((packed)) noidt;

	outb(Kbdcmd, Kbdreset);
	for(int i = 0; i < 100000; i++)
		pause();
	/* no keyboard controller: a trap with no IDT is a triple fault, which resets the CPU */
	__asm__ volatile("lidt %0; int3" : : "m"(noidt));
	archhalt();
}
