#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "fns.h"

char archname[] = "arm64";

/* nothing below RAM is the firmware's in the way the PC's first megabyte is */
uintptr archlowmem = 0;

enum {
	/*
	 * PSCI (ARM DEN 0022, "Arm Power State Coordination Interface"):
	 * the firmware's calls, made by hvc or smc as the device tree's
	 * /psci node says.
	 */
	Psciversion	= 0x84000000,
	Pscioff		= 0x84000008,	/* SYSTEM_OFF */
	Pscireset	= 0x84000009,	/* SYSTEM_RESET */

	/*
	 * Semihosting (ARM's "Semihosting for AArch32 and AArch64"): hlt
	 * #0xf000 with the operation in w0 and its block's address in x1.
	 * QEMU, run with -semihosting, ends with the status asked for by
	 * SYS_EXIT with ADP_Stopped_ApplicationExit (0x20026) and a code,
	 * which is made what x86-64's isa-debug-exit would end QEMU with.
	 */
	Semiexit	= 0x18,
	Appexit		= 0x20026,
	Exitbase	= 0x10,		/* as x86-64's isa-debug-exit: 33 all's well, 35 a panic */

	CpacrFpen	= 3<<20,	/* CPACR_EL1: FP and SIMD not trapped, at EL0 or EL1 */
};

int archelfmachine = 183;	/* EM_AARCH64 */
Mach *machs[Maxmach];
static Mach mach0;
u64 cyclefreq;

void vectors(void);

extern char *bootproblem;	/* boot-linux.c */

void
archinit(void)
{
	if(bootproblem != nil)
		print("torch: boot: %s\n", bootproblem);
	mach0.self = &mach0;
	mach0.machno = 0;
	cpuinit(&mach0);
	machs[0] = &mach0;
	onlinecpus = 1;
	ncpu = 1;
	cyclefreq = sysrd(cntfrq_el0);
}

/* this CPU's exception vectors, Mach and FP; it's mp's from here on */
void
cpuinit(Mach *mp)
{
	syswr(vbar_el1, (uintptr)vectors);
	syswr(tpidr_el1, (uintptr)mp);
	syswr(cpacr_el1, sysrd(cpacr_el1) | CpacrFpen);
	isb();
	trapinit(mp);
}

/* the virtual counter: ordered after what came before it by the isb */
u64
cycles(void)
{
	isb();
	return sysrd(cntvct_el0);
}

/* FP: all zeros is the default, round to nearest with no exception trapped */
static uchar fpdefault[Fpsize] __attribute__((aligned(16)));

void
fpuinit(Proc *p)
{
	memmove(p->fpstate, fpdefault, Fpsize);
}

void
fpureset(void)
{
	fpurestore(fpdefault);
}

/* a Label that enters fn on the stack ending at top, with no frame above it */
void
labelinit(Label *l, void *top, void (*fn)(void))
{
	memset(l, 0, sizeof *l);
	l->sp = (uintptr)top;
	l->pc = (uintptr)fn;
}

/* docs/kernel.md, "From boot to process 1", steps 4 and 5 */
void
platforminit(void)
{
	gicinit();
	clockinit();
	smpinit();
}

void
archwaitkey(void)
{
	while(!uartkey())
		archpause();
}

/* the PCI drivers this kernel is built with (mk/arm64.mk's DRIVERS), offered each function pciinit finds */
void	virtioblkprobe(Pcidev*);
void	ahciprobe(Pcidev*);
void	virtionetprobe(Pcidev*);
void	e1000probe(Pcidev*);
void	rtl8169probe(Pcidev*);
void	virtiogpuprobe(Pcidev*);
void	xhciprobe(Pcidev*);
void	ehciprobe(Pcidev*);
void	ohciprobe(Pcidev*);
void	virtioinputprobe(Pcidev*);
void	hdaprobe(Pcidev*);
void	virtiosoundprobe(Pcidev*);

Pcidrv pcidrivers[] = {
	{virtioblkprobe},
	{ahciprobe},
	{virtionetprobe},
	{e1000probe},
	{rtl8169probe},
	{virtioinputprobe},
	{virtiogpuprobe},
	{xhciprobe},
	{ehciprobe},
	{ohciprobe},
	{hdaprobe},
	{virtiosoundprobe},
	{nil},
};

void
archdevices(void)
{
	uartintr();
}

void
archpause(void)
{
	__asm__ volatile("yield");
}

/*
 * A DSB: every access before it, to memory or a device's registers, is
 * complete before any after it begins (ARM ARM B2.3.11). A DMB orders
 * only what other CPUs see.
 */
void
coherence(void)
{
	dsb(sy);
}

/* RNDR (FEAT_RNG), where the CPU has it: ID_AA64ISAR0_EL1.RNDR, bits 63:60 */
int
archrandom(u64 *v)
{
	u64 ok;

	if((sysrd(id_aa64isar0_el1) >> 60) == 0)
		return 0;
	for(int i = 0; i < 10; i++){
		/* RNDR is S3_3_C2_C4_0; NZCV.Z clear says it's good */
		__asm__ volatile("mrs %0, s3_3_c2_c4_0; cset %1, ne" : "=r"(*v), "=r"(ok) : : "cc");
		if(ok)
			return 1;
	}
	return 0;
}

int
splhi(void)
{
	u64 daif;

	__asm__ volatile("mrs %0, daif; msr daifset, #2" : "=r"(daif) : : "memory");
	return (daif & PsrI) == 0;
}

void
spllo(void)
{
	__asm__ volatile("msr daifclr, #2" : : : "memory");
}

void
splx(int on)
{
	if(on)
		spllo();
	else
		__asm__ volatile("msr daifset, #2" : : : "memory");
}

void
archbreak(void)
{
	__asm__ volatile("brk #0");
}

void
archillegal(void)
{
	__asm__ volatile("udf #0");
}

/* wfi wakes for an interrupt pending though masked, which is taken as they're let in */
void
archidle(void)
{
	__asm__ volatile("msr daifset, #2; wfi; msr daifclr, #2" : : : "memory");
}

noreturn void
archhalt(void)
{
	for(;;)
		__asm__ volatile("msr daifset, #0xf; wfi");
}

/* QEMU's virt machine: the root's compatible says so */
int
qemuvirt(void)
{
	return dtcompatible(dtpath("/"), "linux,dummy-virt");
}

void
archexit(int code)
{
	u64 block[2];
	u64 start;

	if(!qemuvirt())
		return;
	block[0] = Appexit;
	block[1] = (Exitbase + code) << 1 | 1;
	__asm__ volatile("mov w0, %w0; mov x1, %1; hlt #0xf000" : : "r"(Semiexit), "r"(block) : "x0", "x1", "memory");
	/* without -semihosting QEMU takes it for an undefined instruction, which panics: a moment first */
	start = cycles();
	while(cycles() - start < (cyclefreq != 0 ? cyclefreq / 2 : 1000000))
		archpause();
}

/*
 * A PSCI call, by the conduit the device tree names: x0 the function,
 * x1-x3 its arguments; the result in x0.
 */
int
psci(u32 fn, u64 a0, u64 a1, u64 a2)
{
	register u64 x0 __asm__("x0") = fn;
	register u64 x1 __asm__("x1") = a0;
	register u64 x2 __asm__("x2") = a1;
	register u64 x3 __asm__("x3") = a2;
	char *method;
	int node;

	node = dtfind("arm,psci-1.0", -1);
	if(node < 0)
		node = dtfind("arm,psci-0.2", -1);
	if(node < 0)
		node = dtfind("arm,psci", -1);
	method = node >= 0 ? dtstr(node, "method") : nil;
	if(method == nil)
		return -1;
	/* SMCCC 1.0 (ARM DEN 0028): x0-x3 hold results, and x4-x17 may be lost */
	if(strcmp(method, "hvc") == 0)
		__asm__ volatile("hvc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : :
			"x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	else if(strcmp(method, "smc") == 0)
		__asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : :
			"x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	else
		return -1;
	return x0;
}

noreturn void
archreset(void)
{
	splhi();
	psci(Pscireset, 0, 0, 0);
	print("torch: reset: no PSCI to do it\n");
	archhalt();
}

/* power (archfns.h): PSCI's SYSTEM_OFF; no battery or backlight known */
void
archpowerinit(void)
{
}

int
archpower(char *buf, int n)
{
	USED(buf);
	USED(n);
	return 0;
}

int
archpoweroffprep(void)
{
	return psci(Psciversion, 0, 0, 0) < 0 ? -1 : 0;
}

void
archpoweroff(void)
{
	psci(Pscioff, 0, 0, 0);
}

int
archbacklight(void)
{
	return -1;
}

int
archsetbacklight(int v)
{
	USED(v);
	return -1;
}
