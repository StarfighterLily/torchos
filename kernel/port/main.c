#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * main: from the boot path's Bootinfo to process 1.
 * The steps are docs/kernel.md's "From boot to process 1"; so far the
 * console, traps, memory, interrupts, the clock and the keyboard exist,
 * and in place of process 1 there is the kernel monitor.
 *
 * Lines that begin "torch: " are boot diagnostics. They may differ from one
 * machine or firmware to the next, and the test harness leaves them out of
 * transcripts. Everything else printed is behaviour and is compared.
 */

Bootinfo *bootinfo;

static char *memname[Nmemtype] = {
	[Musable] = "usable",
	[Mreserved] = "reserved",
	[Macpireclaim] = "acpi",
	[Macpinvs] = "acpi nvs",
	[Mbad] = "bad",
	[Mloader] = "loader",
	[Mkernel] = "kernel",
	[Mfb] = "framebuffer",
};

/*
 * bootarg("root", buf, n) copies the value of root=... from the command
 * line into buf and returns buf; a word with no = has the value "".
 * Returns nil if the name isn't there.
 */
char*
bootarg(char *name, char *buf, int n)
{
	char *p;
	int len, i;

	len = strlen(name);
	p = bootinfo->cmdline;
	while(p != nil && *p != 0){
		while(*p == ' ')
			p++;
		if(strncmp(p, name, len) == 0 && (p[len] == '=' || p[len] == ' ' || p[len] == 0)){
			p += len;
			if(*p == '=')
				p++;
			for(i = 0; i < n-1 && p[i] != 0 && p[i] != ' '; i++)
				buf[i] = p[i];
			buf[i] = 0;
			return buf;
		}
		while(*p != 0 && *p != ' ')
			p++;
	}
	return nil;
}

/* bootflag("debug", "mem") says whether the command line has debug=mem */
int
bootflag(char *name, char *value)
{
	char buf[32];

	return bootarg(name, buf, sizeof buf) != nil && strcmp(buf, value) == 0;
}

static void
printmem(Bootinfo *bi)
{
	Memrange *r;
	u64 total;

	total = 0;
	for(r = bi->mem; r < bi->mem + bi->nmem; r++)
		if(r->type == Musable || r->type == Mloader || r->type == Mkernel)
			total += r->len;
	print("torch: memory %llu MB in %d ranges\n", total / MB, bi->nmem);
	if(!bootflag("debug", "mem"))
		return;
	for(r = bi->mem; r < bi->mem + bi->nmem; r++)
		print("torch:   %012llx %012llx %s\n", r->base, r->base + r->len, memname[r->type]);
}

/* the rest of main, on a stack of the kernel's own */
static void
main2(void)
{
	char buf[32];

	fbconsinit2();

	/* 4. platform, 5. time, and 6. devices, as far as there are any */
	platforminit();
	timeinit();
	archdevices();
	spllo();

	/* test=NAME: run that self-test (test.c), then end the machine; test=exit just ends it */
	if(bootarg("test", buf, sizeof buf) != nil){
		kerneltest(buf);
		archexit(0);
		print("torch: halted\n");
		archhalt();
	}
	/* 8. process 1, one day. Until then, a command line of the kernel's own */
	monitor();
}

void
main(Bootinfo *bi)
{
	void *stack;

	bootinfo = bi;

	/* 1. early console */
	uartinit();
	fbconsinit(&bi->fb);

	print("Torch %s\n", archname);

	/* 3. CPU (before memory, so a fault in anything later is reported) */
	archinit();

	print("torch: boot %s\n", bi->loader);
	print("torch: cmdline %s\n", bi->cmdline);
	printmem(bi);
	if(bi->fb.va != nil)
		print("torch: fb %dx%d %dbpp at %#llx\n", bi->fb.width, bi->fb.height, bi->fb.bpp, bi->fb.pa);
	for(int i = 0; i < bi->nmods; i++)
		print("torch: module %s %llu bytes\n", bi->mods[i].name, bi->mods[i].len);
	if(bi->rsdp != 0)
		print("torch: rsdp %#llx\n", bi->rsdp);
	if(bi->dtb != 0)
		print("torch: dtb %#llx\n", bi->dtb);
	print("torch: cpus %d\n", bi->ncpus);

	/*
	 * 2. memory. Until mmuinit the kernel runs on the loader's page
	 * tables, and until archstack on the loader's stack.
	 */
	if(bi->hhdm != KZERO)
		panic("the loader's direct map is at %#lx, not KZERO", bi->hhdm);
	pageinit();
	mmuinit();
	lastloginit();
	stack = stackalloc();
	if(stack == nil)
		panic("no memory for the first stack");
	archstack(stack, main2);
}
