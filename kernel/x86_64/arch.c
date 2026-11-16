#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "io.h"

char archname[] = "x86_64";

enum {
	/*
	 * QEMU's isa-debug-exit device (-device isa-debug-exit,iobase=0xf4,iosize=0x04):
	 * writing v ends QEMU with status (v<<1)|1. The harness expects
	 * Exitbase+0, which is status 33; a panic will use Exitbase+1 (35).
	 * On machines without the device the port is unused and the write does nothing.
	 */
	Debugexit	= 0xf4,
	Exitbase	= 0x10,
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
}
