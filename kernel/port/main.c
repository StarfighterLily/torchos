#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * main: from the boot path's Bootinfo to process 1.
 * The steps are docs/kernel.md's "From boot to process 1"; so far the
 * console, traps, memory, interrupts, the clock and the keyboard exist,
 * then process 1, /bin/init.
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

/*
 * A new machine's boot, a step at a time (docs/bringup.md, "First boots").
 * debug=step says what's next and waits for a key. debug=early paints a bar
 * across the screen at each step, for when there's nothing to read: the
 * last says how far it got. It needs only where the screen is, not how its
 * pixels are laid out, though the colours are then whatever they are.
 */
static void
step(char *name)
{
	enum { Barhigh = 12 };
	static u32 colour[] = {0xffffff, 0xff0000, 0x00ff00, 0x0000ff, 0xffff00, 0x00ffff, 0xff00ff, 0xff8000};
	static int n;
	Fbinfo *fb;
	uchar *row;
	u32 v;

	if(bootflag("debug", "early")){
		fb = &bootinfo->fb;
		v = colour[n % nelem(colour)];
		for(int y = n*Barhigh; fb->va != nil && y < (n + 1)*Barhigh && y < fb->height; y++){
			row = (uchar*)fb->va + (usize)y*fb->stride;
			for(int x = 0; x < fb->stride; x++)
				row[x] = fb->bpp == 32 ? v >> 8*(x & 3) : 0xff;
		}
	}
	n++;
	if(!bootflag("debug", "step"))
		return;
	print("torch: step %d, %s: press a key\n", n, name);
	consflush(Csync);
	archwaitkey();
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

/*
 * The first process's surroundings (docs/kernel.md, "From boot to process
 * 1", step 8): the devices' init, which may want a process, and a
 * namespace with #R at /, #c at /dev, #e at /env and #p at /proc, enough
 * for a program run as process 1 by init=. /bin/init makes its own from
 * /lib/namespace.
 */

static void
firstproc(void)
{
	devinit();
	up->pgrp = newpgrp();
	up->fgrp = newfgrp();
	up->egrp = newegrp();
	up->rgrp = newrgrp();
	up->slash = namec("#R", Aaccess, 0, 0);
	free(up->slash->name);
	up->slash->name = kstrdup("/");
	incref(&up->slash->ref);
	up->dot = up->slash;
	kbind("#c", "/dev", MREPL);
	kbind("#e", "/env", MREPL|MCREATE);
	kbind("#p", "/proc", MREPL);
}

/* test=NAME: run that self-test (test.c), then end the machine; test=exit just ends it */
static void
testproc(void *name)
{
	firstproc();
	kerneltest(name);
	archstop();
	consseize();
	consflush(Csync);
	archexit(0);
	print("torch: halted\n");
	archhalt();
}

/*
 * Process 1 is /bin/init, or the program init=PATH names, a user process
 * in the namespace above.
 */
static char initpath[Maxpath+1] = "/bin/init";

static void
init0(void)
{
	char *argv[2];

	spllo();
	firstproc();
	if(waserror())
		panic("init: no /dev/cons: %s", up->errstr);
	for(int fd = 0; fd < 3; fd++)
		kopen("/dev/cons", fd == 0 ? OREAD : OWRITE);
	poperror();
	up->ureg = kstackureg(up->kstack);
	argv[0] = initpath;
	argv[1] = nil;
	if(waserror())
		panic("init: can't exec %s: %s", initpath, up->errstr);
	kexec(initpath, argv, 1);
	poperror();
	touser(up->ureg);
}

static Proc*
userinit(void)
{
	Proc *p;

	p = newproc("init");
	if(p == nil)
		return nil;
	p->noteid = p->pid;
	p->plimit = newplimit(nil, Maxproc, p->pid);
	if(p->plimit == nil)
		return nil;
	labelinit(&p->sched, p->ureg = kstackureg(p->kstack), init0);
	initproc = p;
	ready(p);
	return p;
}

/* the other CPUs, as many as cpus=N on the command line says; from here they look for processes to run */
static void
cpusinit(void)
{
	char buf[8];
	int max;

	max = Maxmach;
	if(bootarg("cpus", buf, sizeof buf) != nil){
		max = 0;
		for(char *p = buf; *p >= '0' && *p <= '9' && max < Maxmach; p++)
			max = max*10 + (*p - '0');
		if(max < 1 || max > Maxmach)
			max = max < 1 ? 1 : Maxmach;
	}
	archcpus(max);
	print("torch: cpus %d running of %d\n", ncpu, bootinfo->ncpus);
}

/* the rest of main, on a stack of the kernel's own, which becomes this CPU's scheduler's */
static void
main2(void)
{
	static char test[32];
	Proc *p;

	step("the console's memory");
	fbconsinit2();

	/* 4. platform, 5. time, and 6. devices, as far as there are any */
	step("the platform");
	platforminit();
	step("time");
	timeinit();
	step("the machine's own devices");
	archdevices();
	step("the kernel's devices");
	devreset();
	step("pci");
	pciinit();
	step("the other cpus");
	cpusinit();
	step("processes");

	/* 8. process 1; or a self-test in a kernel process */
	if(bootarg("test", test, sizeof test) != nil)
		p = kproc("ktest", testproc, test);
	else{
		bootarg("init", initpath, sizeof initpath);
		p = userinit();
	}
	if(p == nil)
		panic("no memory for the first process");
	schedinit();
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
	step("traps");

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
	step("memory");
	pageinit();
	step("paging");
	mmuinit();
	step("lastlog");
	lastloginit();
	stack = stackalloc();
	if(stack == nil)
		panic("no memory for the first stack");
	archstack(stack, main2);
}
