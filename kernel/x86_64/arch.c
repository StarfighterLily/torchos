#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

char archname[] = "x86_64";

/* the first megabyte is the firmware's, and where CPUs the loader didn't start would begin, in real mode */
uintptr archlowmem = 1*MB;

enum {
	/*
	 * QEMU's isa-debug-exit device (-device isa-debug-exit,iobase=0xf4,iosize=0x04):
	 * writing v ends QEMU with status (v<<1)|1. The harness expects
	 * Exitbase+0, which is status 33; a panic will use Exitbase+1 (35).
	 * It's written only in a virtual machine: on a PC the port is among the FPU's.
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

	Gsbase		= 0xc0000101,	/* MSRs: GS's base now, and the one swapgs exchanges it with (SDM vol. 4) */
	Kgsbase		= 0xc0000102,

	/* the syscall instruction's MSRs (SDM vol. 3, 5.8.8) */
	Efer		= 0xc0000080,
	Efersce		= 1<<0,
	Star		= 0xc0000081,	/* selectors: the kernel's at 32, the user's base at 48 */
	Lstar		= 0xc0000082,	/* where syscall goes */
	Sfmask		= 0xc0000084,	/* rflags bits syscall clears */

	/*
	 * AMD family 12h's erratum 665, "Integer Divide Instruction May Cause
	 * Unpredictable Behavior" (Revision Guide for AMD Family 12h
	 * Processors, 44739): bit 31 of DE_CFG is the fix, which firmware
	 * should have made and Linux makes whatever it did.
	 */
	Decfg		= 0xc0011029,
	Decfgdiv	= 31,
};

_Static_assert(offsetof(Mach, kstack) == 8 && offsetof(Mach, usp) == 16, "entry.S knows where these are");

void syscallentry(void);
static void fpuarchinit(void);
static int divfix(void);

int archelfmachine = 62;	/* EM_X86_64 */
Mach *machs[Maxmach];
static Mach mach0;

void
archinit(void)
{
	if(divfix())
		print("torch: cpu: division made safe (erratum 665)\n");
	mach0.self = &mach0;
	mach0.machno = 0;
	cpuinit(&mach0);
	machs[0] = &mach0;
	onlinecpus = 1;
	ncpu = 1;
}

/*
 * This CPU's own tables and registers, mp being its Mach from here on.
 * GS's base is the Mach while in the kernel (machp reads through it), and
 * is set after trapinit, which loads GS and so may clear it.
 */
void
cpuinit(Mach *mp)
{
	divfix();
	trapinit(mp);
	wrmsr(Gsbase, (uintptr)mp);
	wrmsr(Kgsbase, 0);

	/*
	 * syscall loads CS from STAR[47:32] and SS from that plus 8; sysret
	 * CS from STAR[63:48] plus 16 and SS plus 8, so the user's base is
	 * Kds, putting Uds and Ucs where trap.c's GDT has them. Interrupts,
	 * direction, trap, alignment, nested-task and I/O privilege flags are
	 * cleared on entry: a user can set NT with popf, and iretq with NT
	 * set faults in ring 0 (interrupt gates clear it themselves).
	 */
	wrmsr(Star, (u64)Kds << 48 | (u64)Kcs << 32);
	wrmsr(Lstar, (uintptr)syscallentry);
	wrmsr(Sfmask, Flagsif | 1<<10 | 1<<8 | 1<<18 | 1<<14 | 3<<12);
	wrmsr(Efer, rdmsr(Efer) | Efersce);
	fpuarchinit();
}

/* cpuid 1, ecx: bit 31 is for hypervisors to say there is one */
int
virtualised(void)
{
	u32 ax, bx, cx, dx;

	cpuid(1, 0, &ax, &bx, &cx, &dx);
	return cx >> 31;
}

int
amdfamily(void)
{
	u32 ax, bx, cx, dx;

	cpuid(0, 0, &ax, &bx, &cx, &dx);
	if(bx != 0x68747541 || dx != 0x69746e65 || cx != 0x444d4163)	/* AuthenticAMD */
		return 0;
	cpuid(1, 0, &ax, &bx, &cx, &dx);
	return (ax >> 8 & 0xf) == 0xf ? 0xf + (ax >> 20 & 0xff) : (ax >> 8 & 0xf);
}

/* 1 if this CPU had to be told to divide properly. A virtual one is the host's to tell, and its MSR may fault */
static int
divfix(void)
{
	u64 v;

	if(amdfamily() != 0x12 || virtualised())
		return 0;
	v = rdmsr(Decfg);
	if(v & 1ULL<<Decfgdiv)
		return 0;
	wrmsr(Decfg, v | 1ULL<<Decfgdiv);
	return 1;
}

u64
cycles(void)
{
	return rdtsc();
}

/*
 * FP and SIMD: x87 and SSE through fxsave and fxrstor (SDM vol. 1, 10.5);
 * AVX's registers (xsave) when something needs them. The default is
 * fninit's x87 control word, 0x37f, and SSE's MXCSR, 0x1f80: every
 * exception masked, round to nearest.
 */
enum {
	Cr0mp	= 1<<1,		/* wait/fwait honour TS */
	Cr0em	= 1<<2,		/* x87 emulated: off */
	Cr0ts	= 1<<3,
	Cr4osfxsr = 1<<9,	/* fxsave and SSE */
	Cr4osxmmexcpt = 1<<10,	/* SIMD exceptions as #XM */
};

static uchar fpdefault[Fpsize] __attribute__((aligned(16)));

static void
fpuarchinit(void)
{
	putcr0((getcr0() | Cr0mp) & ~(Cr0em | Cr0ts));
	putcr4(getcr4() | Cr4osfxsr | Cr4osxmmexcpt);
	__asm__ volatile("fninit");
	fpdefault[0] = 0x7f;			/* FCW 0x037f */
	fpdefault[1] = 0x03;
	fpdefault[24] = 0x80;			/* MXCSR 0x1f80 */
	fpdefault[25] = 0x1f;
	fpdefault[28] = 0xff;			/* MXCSR_MASK: what fxrstor allows */
	fpdefault[29] = 0xff;
}

void
fpuinit(Proc *p)
{
	memmove(p->fpstate, fpdefault, Fpsize);
}

void
fpusave(uchar *s)
{
	__asm__ volatile("fxsave64 %0" : "=m"(*(uchar(*)[512])s));
}

void
fpurestore(uchar *s)
{
	__asm__ volatile("fxrstor64 %0" : : "m"(*(uchar(*)[512])s));
}

void
fpureset(void)
{
	fpurestore(fpdefault);
}

/* a Label that enters fn on the stack ending at top, with a return address of 0 where a backtrace stops */
void
labelinit(Label *l, void *top, void (*fn)(void))
{
	uintptr *sp;

	memset(l, 0, sizeof *l);
	sp = (uintptr*)top - 1;
	*sp = 0;
	l->sp = (uintptr)sp;
	l->pc = (uintptr)fn;
}

/* docs/kernel.md, "From boot to process 1", steps 4 and 5 */
void
platforminit(void)
{
	mtrrinit();
	acpiinit();
	apicinit();
	ioapicinit();
	clockinit();
	smpinit();
}

/*
 * The keyboard controller asked by hand (its ports are i8042.c's, which
 * isn't started): a key's press, not its release or the mouse's.
 */
void
archwaitkey(void)
{
	enum { Kbdstatus = 0x64, Kbddata = 0x60, Full = 1<<0, Aux = 1<<5, Up = 0x80 };
	u8 s, c;

	for(;;){
		s = inb(Kbdstatus);
		if(s != 0xff && (s & Full)){
			c = inb(Kbddata);
			if((s & Aux) == 0 && (c & Up) == 0)
				return;
		}
		if(uartkey())
			return;
		pause();
	}
}

/* the PCI drivers this kernel is built with (mk/x86_64.mk's DRIVERS), offered each function pciinit finds */
void	virtioblkprobe(Pcidev*);
void	ahciprobe(Pcidev*);
void	virtionetprobe(Pcidev*);
void	e1000probe(Pcidev*);
void	rtl8169probe(Pcidev*);
void	virtiogpuprobe(Pcidev*);
void	bochsvgaprobe(Pcidev*);
void	xhciprobe(Pcidev*);
void	ehciprobe(Pcidev*);
void	ohciprobe(Pcidev*);
void	virtioinputprobe(Pcidev*);
void	hdaprobe(Pcidev*);
void	virtiosoundprobe(Pcidev*);
void	ac97probe(Pcidev*);

Pcidrv pcidrivers[] = {
	{virtioblkprobe},
	{ahciprobe},
	{virtionetprobe},
	{e1000probe},
	{rtl8169probe},
	{virtioinputprobe},
	{virtiogpuprobe},	/* before the VGA it may be too */
	{bochsvgaprobe},
	{xhciprobe},
	{ehciprobe},
	{ohciprobe},
	{hdaprobe},
	{virtiosoundprobe},
	{ac97probe},
	{nil},
};

void
archdevices(void)
{
	uartintr();
	if(acpi.no8042 && !bootflag("i8042", "force"))
		print("torch: i8042: the firmware says there is none (i8042=force to look anyway)\n");
	else
		i8042init();
}

void
archpause(void)
{
	pause();
}

/* a PC's devices see memory as its CPUs do: a fence is enough */
void
coherence(void)
{
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
}

enum {
	Rdrand	= 1<<30,	/* cpuid 1, ecx (SDM vol. 1, 7.3.17) */
};

/* RDRAND, which may have none for a moment: Intel says ten tries are enough unless it's broken */
int
archrandom(u64 *v)
{
	static int has;		/* 1 no, 2 yes: cpuid is slow in a virtual machine */
	u32 ax, bx, cx, dx;
	u8 ok;

	if(has == 0){
		cpuid(1, 0, &ax, &bx, &cx, &dx);
		has = cx & Rdrand ? 2 : 1;
	}
	if(has == 1)
		return 0;
	for(int i = 0; i < 10; i++){
		__asm__ volatile("rdrand %0; setc %1" : "=r"(*v), "=qm"(ok) : : "cc");
		if(ok)
			return 1;
	}
	return 0;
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
	u64 start;

	if(!virtualised())
		return;
	outl(Debugexit, Exitbase + code);
	/*
	 * QEMU ends a moment after the write, not at it: without the wait
	 * the caller's next print sometimes gets its first bytes out. Half a
	 * second, since the host may be busy (cycles alone when the clock
	 * hasn't been calibrated).
	 */
	start = rdtsc();
	while(rdtsc() - start < (cyclefreq != 0 ? cyclefreq / 2 : 1000000000))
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
