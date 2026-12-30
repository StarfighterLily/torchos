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

/* this CPU's exception vectors and Mach (its FP is on: cpu.S's fpuon, at entry); it's mp's from here on */
void
cpuinit(Mach *mp)
{
	syswr(vbar_el1, (uintptr)vectors);
	syswr(tpidr_el1, (uintptr)mp);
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
static _Alignas(16) uchar fpdefault[Fpsize];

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
	if((sysrd(id_aa64isar0_el1) >> 60) == 0)
		return 0;
	for(int i = 0; i < 10; i++)
		if(rndr64(v))
			return 1;
	return 0;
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
	semihost(Semiexit, block);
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
	if(strcmp(method, "hvc") == 0)
		return hvccall(fn, a0, a1, a2);
	if(strcmp(method, "smc") == 0)
		return smccall(fn, a0, a1, a2);
	return -1;
}

noreturn void
archreset(void)
{
	splhi();
	psci(Pscireset, 0, 0, 0);
	print("torch: reset: no PSCI to do it\n");
	archhalt();
}

/*
 * MIDR_EL1's part numbers of ARM's own cores (its implementer is 0x41, 'A'),
 * each from the core's Technical Reference Manual.
 */
static struct {
	int	part;
	char	*name;
} cores[] = {
	{0xd04, "Cortex-A35"}, {0xd03, "Cortex-A53"}, {0xd05, "Cortex-A55"}, {0xd07, "Cortex-A57"}, {0xd08, "Cortex-A72"},
	{0xd09, "Cortex-A73"}, {0xd0a, "Cortex-A75"}, {0xd0b, "Cortex-A76"}, {0xd0c, "Neoverse N1"}, {0xd41, "Cortex-A78"},
	{0xd40, "Neoverse V1"}, {0xd49, "Neoverse N2"},
};

/*
 * ARM ARM (DDI 0487), D17.2: MIDR_EL1, and the fields of 4 bits in
 * ID_AA64PFR0_EL1 (FP 16, AdvSIMD 20: 15 for none) and
 * ID_AA64ISAR0_EL1 (AES 4, SHA1 8, SHA2 12, CRC32 16, Atomic 20, RNDR 60:
 * 0 for none). No mhz: nothing says how fast it runs, the generic timer
 * being its own clock.
 */
int
archcputype(char *buf, int n)
{
	u64 id, isar, pfr;
	char *name;
	int k;

	id = sysrd(midr_el1);
	isar = sysrd(id_aa64isar0_el1);
	pfr = sysrd(id_aa64pfr0_el1);
	name = "an AArch64 CPU without a name";
	if((id >> 24 & 0xff) == 0x41)
		for(k = 0; k < (int)nelem(cores); k++)
			if(cores[k].part == (int)(id >> 4 & 0xfff))
				name = cores[k].name;
	k = snprint(buf, n, "%s\n", name);
	k += snprint(buf + k, n - k, "type %s implementer %#llx part %#llx variant %llu revision %llu\n", archname,
		id >> 24 & 0xff, id >> 4 & 0xfff, id >> 20 & 0xf, id & 0xf);
	k += snprint(buf + k, n - k, "features%s%s%s%s%s%s%s%s\n",
		(pfr >> 16 & 0xf) != 0xf ? " fp" : "", (pfr >> 20 & 0xf) != 0xf ? " asimd" : "",
		isar >> 4 & 0xf ? " aes" : "", isar >> 8 & 0xf ? " sha1" : "", isar >> 12 & 0xf ? " sha2" : "",
		isar >> 16 & 0xf ? " crc32" : "", isar >> 20 & 0xf ? " atomics" : "", isar >> 60 & 0xf ? " rndr" : "");
	return k;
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
