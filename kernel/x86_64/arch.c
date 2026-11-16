#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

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
	 * since): what's tried where the FADT has no reset register.
	 */
	Kbdcmd		= 0x64,
	Kbdreset	= 0xfe,

	Flagsif		= 1<<9,		/* rflags: interrupts are on */
};

void trapinit(void);

void
archinit(void)
{
	trapinit();
}

/* docs/kernel.md, "From boot to process 1", steps 4 and 5 */
void
platforminit(void)
{
	acpiinit();
	apicinit();
	ioapicinit();
	clockinit();
}

void
archdevices(void)
{
	uartintr();
	if(acpi.no8042 && !bootflag("i8042", "force"))
		print("torch: i8042: the firmware says there is none (i8042=force to look anyway)\n");
	else
		i8042init();
}

int
splhi(void)
{
	u64 flags;

	__asm__ volatile("pushfq; popq %0; cli" : "=r"(flags));
	return (flags & Flagsif) != 0;
}

void
spllo(void)
{
	__asm__ volatile("sti");
}

void
splx(int on)
{
	if(on)
		__asm__ volatile("sti");
	else
		__asm__ volatile("cli");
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

	splhi();
	if(acpi.hasreset){
		print("torch: reset through the FADT's register\n");
		acpireset();
	}
	outb(Kbdcmd, Kbdreset);
	for(int i = 0; i < 100000; i++)
		pause();
	/* no keyboard controller: a trap with no IDT is a triple fault, which resets the CPU */
	__asm__ volatile("lidt %0; int3" : : "m"(noidt));
	archhalt();
}
