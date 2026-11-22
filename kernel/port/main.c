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

/*
 * The first process's surroundings (docs/kernel.md, "From boot to process
 * 1", step 8): the devices' init, which may want a process, and a
 * namespace with #R at /, #c at /dev, #e at /env and #p at /proc. (init
 * binds these itself once there is a bind call, N4.)
 */
static void
mountdev(char *dev, char *at)
{
	Chan *c, *old;

	c = namec(dev, Aaccess, 0, 0);
	old = namec(at, Aaccess, 0, 0);
	cmount(c, old);
	cclose(c);
	cclose(old);
}

static void
firstproc(void)
{
	devinit();
	up->pgrp = newpgrp();
	up->fgrp = newfgrp();
	up->egrp = newegrp();
	up->slash = namec("#R", Aaccess, 0, 0);
	free(up->slash->name);
	up->slash->name = kstrdup("/");
	incref(&up->slash->ref);
	up->dot = up->slash;
	mountdev("#c", "/dev");
	mountdev("#e", "/env");
	mountdev("#p", "/proc");
}

/* test=NAME: run that self-test (test.c), then end the machine; test=exit just ends it */
static void
testproc(void *name)
{
	firstproc();
	kerneltest(name);
	archexit(0);
	print("torch: halted\n");
	archhalt();
}

/*
 * Process 1 is /bin/init, or the program init=PATH names, a user process
 * in the namespace above. The word monitor on the command line runs the
 * kernel monitor instead, for the console's cases until they move to rc.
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

static void
monitorproc(void *v)
{
	USED(v);
	firstproc();
	monitor();
}

/* the rest of main, on a stack of the kernel's own, which becomes this CPU's scheduler's */
static void
main2(void)
{
	static char test[32];
	Proc *p;

	fbconsinit2();

	/* 4. platform, 5. time, and 6. devices, as far as there are any */
	platforminit();
	timeinit();
	archdevices();
	devreset();

	/* 8. process 1; or a self-test, or the monitor, in a kernel process */
	if(bootarg("test", test, sizeof test) != nil)
		p = kproc("ktest", testproc, test);
	else if(bootarg("monitor", test, sizeof test) != nil)
		p = kproc("kmonitor", monitorproc, nil);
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
