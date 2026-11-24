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
	Vspurious = 0xff,	/* the local APIC's spurious interrupt: its low four bits must be ones on old CPUs */
};

/* acpi.c */
void	acpiinit(void);
void	acpireset(void);

/* apic.c */
void	apicinit(void);
u32	lapicid(void);
void	lapiceoi(void);
void	lapictimerstart(void);		/* count down from the top, for calibration */
u32	lapictimerstop(void);		/* how far it got */
void	lapictimerhz(u32 count);	/* interrupt on Vtimer every count */

/* ioapic.c */
void	ioapicinit(void);
int	ioapicenable(int irq, int vector);

/* hpet.c */
int	hpetinit(void);			/* 1 if there is one and it counts */
u64	hpetns(void);

/* tsc.c */
void	clockinit(void);

/* trap.c */
void	tssrsp0(uintptr);
int	vectorenable(int v, void (*f)(Ureg*, void*), void *arg, char *name);

/* drivers the PC always has, started by archdevices */
void	uartintr(void);			/* drivers/uart16550.c: take input */
void	i8042init(void);		/* drivers/i8042.c */
