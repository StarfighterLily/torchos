/*
 * fns.h: x86-64's own functions and tables, shared between its files and
 * the PC's drivers. Nothing in port/ sees this.
 */

typedef struct Acpi	Acpi;
typedef struct Gas	Gas;

/* ACPI's "generic address": a register that may be in memory, I/O ports or PCI configuration space */
struct Gas {
	u8	space;		/* Gasmem... */
	u64	addr;
};

enum {
	Gasmem	= 0,
	Gasio	= 1,
	Gaspci	= 2,

	Maxioapic = 8,
	Nisa	= 16,
};

/* what the ACPI static tables said (acpi.c); all zero on a machine without them */
struct Acpi {
	u64	lapicpa;	/* the local APIC's registers */
	int	ncpu;
	struct {
		u64	pa;
		u32	gsibase;	/* the number of its first input among all the machine's interrupt lines */
	} ioapic[Maxioapic];
	int	nioapic;
	struct {
		u32	gsi;		/* the line ISA interrupt i arrives on */
		u16	flags;		/* MADT interrupt override flags: polarity, trigger */
	} isa[Nisa];
	u64	hpetpa;		/* 0 if there's no HPET */
	u64	ecam;		/* PCI Express configuration space for buses busfirst to buslast; 0 if none */
	u8	busfirst, buslast;
	int	hasreset;	/* the FADT has a reset register */
	Gas	reset;
	u8	resetval;
	u8	century;	/* the CMOS register holding the century; 0 if none */
	int	no8042;		/* the FADT says there's no keyboard controller */
};

extern Acpi acpi;

enum {
	/*
	 * Interrupt vectors. The 8259s are given 32 to 47 and masked, so
	 * all that can arrive there is one of their spurious interrupts.
	 */
	Vpic	= 32,
	Virq	= 48,		/* the sixteen ISA lines, through the IOAPIC */
	Vmsi	= 64,		/* up to Vtimer: message-signalled interrupts, one vector each */
	Vtimer	= 0xf0,		/* the local APIC's timer */
	Vresched = 0xf1,	/* from another CPU (smp.c): there's something to run */
	Vtlb	= 0xf2,		/* and: flush the TLB */

	Ipifixed = 0<<8,	/* lapicipi: these and a vector */
	Ipinmi	= 4<<8,
	Vspurious = 0xff,	/* the local APIC's spurious interrupt: its low four bits must be ones on old CPUs */
};

/* acpi.c */
void	acpiinit(void);
void	acpireset(void);

/* apic.c */
void	apicinit(void);
int	lapicinit(void);		/* this CPU's; -1 if it can't be used */
void	lapicipi(u32 id, u32 what);	/* Ipi..., to the CPU with that APIC id */
u32	lapicid(void);
void	lapiceoi(void);
void	lapictimerstart(void);		/* count down from the top, for calibration */
u32	lapictimerstop(void);		/* how far it got */
void	lapictimerhz(u32 count);	/* interrupt on Vtimer every count */

/* ioapic.c */
void	ioapicinit(void);
int	ioapicenable(int irq, int vector);
int	ioapicline(u32 gsi, int level, int low, int vector);	/* -1 if no IOAPIC has it */
void	ioapicmask(u32 gsi);
u32	ioapicsci(int irq, int *level, int *low);

/* uacpi.c, what uACPI calls; aml.c, what calls it */
void	uacpiwork(void);		/* what uACPI has put off, then wait for more */
void	uacpikick(void);
int	ecdue(void);
void	amlinit(void);

/*
 * a*b >> 32, in 64 bits, from the 32-bit halves: the clocks' fixed-point
 * scale (hpet.c, tsc.c), without a 128-bit product, which QBE hasn't (D18)
 */
static inline u64
mulshr32(u64 a, u64 b)
{
	u64 ah, al, bh, bl;

	ah = a >> 32;
	al = a & 0xffffffff;
	bh = b >> 32;
	bl = b & 0xffffffff;
	return (ah*bh << 32) + ah*bl + al*bh + (al*bl >> 32);
}

/* hpet.c */
int	hpetinit(void);			/* 1 if there is one and it counts */
u64	hpetns(void);

/* tsc.c */
void	clockinit(void);
void	clockcpuinit(void);		/* the tick, on another CPU */
void	tscwarp(int);			/* 0 the first CPU, 1 the new one: do their counters agree? */

/* mmu.c */
void	mmucpuinit(void);
void	mmushot(void);

/* arch.c */
void	cpuinit(Mach*);
int	virtualised(void);		/* a hypervisor says it's one */
int	amdfamily(void);		/* 0 if it isn't AMD's */

/* mtrr.c */
void	mtrrinit(void);
void	mtrrcpuinit(void);		/* another CPU's made the first's */
void	mtrrsay(int cpu);		/* print whether they had to be */

/* smp.c */
void	smpinit(void);
Mach*	machbyapic(u32 id);

/* boot-limine.c */
void	bootcpustart(Cpuinfo*, void (*)(void*), void*);	/* that CPU calls the function, on the loader's stack and tables */

/* trap.c */
void	trapinit(Mach*);		/* this CPU's tables; m->arch is its Cpu */
void	tssrsp0(uintptr);
extern usize cpusize;			/* bytes in a Cpu */
void	trapstopped(int cpu);		/* print where a CPU was when archstop stopped it */
int	vectorenable(int v, void (*f)(Ureg*, void*), void *arg, char *name);
int	gsienable(u32 gsi, int level, int low, void (*f)(Ureg*, void*), void *arg, char *name);	/* an interrupt line, shared or not */
void	linepoll(Ureg*);		/* at the first CPU's tick: those that are masked */
int	scienable(int irq, void (*f)(Ureg*, void*), void *arg, char *name);	/* ACPI's own */

/* drivers the PC always has, started by archdevices */
int	uartkey(void);			/* a byte came, and is dropped */
void	uartintr(void);			/* every line there is, by interrupt, for #t */
void	i8042init(void);		/* drivers/i8042.c */
