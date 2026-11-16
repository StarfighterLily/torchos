#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

/*
 * Segments, the task state, and traps.
 *
 * Long mode uses segments for almost nothing, but the CPU still wants a GDT
 * with code and data descriptors for each privilege level, and a TSS to say
 * which stack to take when a trap arrives: the kernel stack of the process
 * that was in user mode (rsp0, from N3), or one of the spare stacks below
 * for the traps that mustn't trust the stack they interrupt.
 *
 * Vectors from 32 up are interrupts: each has a list of handlers
 * (vectorenable; for a device's line, intrenable), called with interrupts
 * off, after which the local APIC is told the interrupt is over.
 *
 * One CPU so far: the GDT and TSS become per-CPU (in Mach) at N6.
 */

typedef struct Tss Tss;
struct Tss {
	u32	_0;
	u64	rsp[3];		/* rsp[0]: the stack for a trap from user mode */
	u64	_1;
	u64	ist[7];		/* stacks a gate can ask for by number, 1 to 7 */
	u64	_2;
	u16	_3;
	u16	iomap;
} __attribute__((packed));

typedef struct Gate Gate;
struct Gate {
	u16	off0;
	u16	sel;
	u8	ist;
	u8	type;
	u16	off1;
	u32	off2;
	u32	_0;
};

typedef struct Tabptr Tabptr;	/* what lgdt and lidt take */
struct Tabptr {
	u16	limit;
	u64	base;
} __attribute__((packed));

enum {
	Istdouble = 1,		/* the double fault's stack: it's what a kernel stack overflow ends in */
	Istnmi	= 2,		/* the NMI's: it can arrive anywhere, even mid-switch */
	Iststack = 8*KB,

	Intgate	= 0x8e,		/* present, ring 0, interrupt gate: interrupts off on entry */
};

typedef struct Vctl Vctl;
struct Vctl {
	Vctl	*next;
	void	(*f)(Ureg*, void*);
	void	*arg;
	char	*name;
};

static Vctl *vctl[256];

extern uchar trapstubs[];
void gdtload(Tabptr*, u64 cs, u64 ds);

static u64 gdt[7];
static Tss tss;
static Gate idt[256];
static uchar iststack[2][Iststack] __attribute__((aligned(16)));

static char *excname[Nexception] = {
	[0] = "divide error",
	[1] = "debug",
	[2] = "nmi",
	[3] = "breakpoint",
	[4] = "overflow",
	[5] = "bounds",
	[6] = "illegal instruction",
	[7] = "fpu not available",
	[8] = "double fault",
	[10] = "invalid tss",
	[11] = "segment not present",
	[12] = "stack segment",
	[13] = "general protection",
	[14] = "page fault",
	[16] = "fpu error",
	[17] = "alignment",
	[18] = "machine check",
	[19] = "simd error",
	[21] = "control protection",
};

void
trapinit(void)
{
	Tabptr p;
	u64 base;

	gdt[Kcs>>3] = 0x00af9a000000ffffULL;	/* code, 64-bit, ring 0 */
	gdt[Kds>>3] = 0x00cf92000000ffffULL;	/* data, ring 0 */
	gdt[Uds>>3] = 0x00cff2000000ffffULL;	/* data, ring 3 */
	gdt[Ucs>>3] = 0x00affa000000ffffULL;	/* code, 64-bit, ring 3 */

	tss.ist[Istdouble-1] = (uintptr)iststack[0] + Iststack;
	tss.ist[Istnmi-1] = (uintptr)iststack[1] + Iststack;
	tss.iomap = sizeof tss;			/* no I/O permission map */
	base = (uintptr)&tss;
	gdt[Tsssel>>3] = (sizeof tss - 1) | (base & 0xffffff) << 16 | 0x89ULL << 40 | (base >> 24 & 0xff) << 56;
	gdt[(Tsssel>>3) + 1] = base >> 32;

	p.limit = sizeof gdt - 1;
	p.base = (uintptr)gdt;
	gdtload(&p, Kcs, Kds);
	__asm__ volatile("ltr %w0" : : "r"((u16)Tsssel));

	for(int i = 0; i < 256; i++){
		base = (uintptr)trapstubs + 16*i;
		idt[i].off0 = base;
		idt[i].off1 = base >> 16;
		idt[i].off2 = base >> 32;
		idt[i].sel = Kcs;
		idt[i].type = Intgate;
	}
	idt[Vdouble].ist = Istdouble;
	idt[Vnmi].ist = Istnmi;
	p.limit = sizeof idt - 1;
	p.base = (uintptr)idt;
	__asm__ volatile("lidt %0" : : "m"(p));
}

int
vectorenable(int v, void (*f)(Ureg*, void*), void *arg, char *name)
{
	Vctl *c;
	int s;

	c = malloc(sizeof *c);
	if(c == nil)
		return -1;
	c->f = f;
	c->arg = arg;
	c->name = name;
	s = splhi();
	c->next = vctl[v];
	vctl[v] = c;
	splx(s);
	return 0;
}

int
intrenable(int irq, void (*f)(Ureg*, void*), void *arg, char *name)
{
	if(irq < 0 || irq >= Nisa || vectorenable(Virq + irq, f, arg, name) < 0)
		return -1;
	return ioapicenable(irq, Virq + irq);
}

static void
intr(Ureg *u)
{
	static int complained;
	Vctl *c;
	int v;

	v = u->type;
	nintr++;
	/*
	 * Spurious interrupts: a controller raised its line to the CPU and
	 * the cause went away first. The 8259s (all masked) deliver theirs
	 * on their lines 7 and 15; the local APIC has a vector for its own
	 * and wants no end-of-interrupt for it (SDM vol. 3, 11.9).
	 */
	if((v >= Vpic && v < Vpic + 16) || v == Vspurious)
		return;
	for(c = vctl[v]; c != nil; c = c->next)
		c->f(u, c->arg);
	if(vctl[v] == nil && complained++ < 8)
		print("torch: interrupt on vector %d, which nothing asked for\n", v);
	lapiceoi();
}

/*
 * Every trap arrives here from entry.S with the interrupted registers in u.
 * Returning resumes what was interrupted.
 *
 * So far a fault in the kernel is a panic. From N3 a fault from user mode
 * becomes a note to the process (docs/kernel.md, "Killing and notes").
 */
void
trap(Ureg *u)
{
	u64 addr;

	if(u->type >= Nexception){
		intr(u);
		return;
	}
	switch(u->type){
	case Vbreak:
		print("trap: breakpoint\n");
		return;
	case Vdouble:
		/*
		 * A kernel stack that runs into its guard page faults, and the
		 * CPU, with no stack to report that on, double faults instead;
		 * this handler has a stack of its own (Istdouble). cr2 still
		 * holds the address that couldn't be written.
		 */
		addr = getcr2();
		if(addr >= VMAP && addr < VMAP + VMAPSIZE && u->sp - addr < 2*PGSIZE)
			panicureg(u, "kernel stack overflow");
		break;
	case Vpage:
		addr = getcr2();
		panicureg(u, "fault %s addr=%#llx", (u->error & 0x10) ? "exec" : (u->error & 2) ? "write" : "read", addr);
	}
	if(u->type < Nexception && excname[u->type] != nil)
		panicureg(u, "trap: %s", excname[u->type]);
	panicureg(u, "trap: unexpected vector %llu", u->type);
}

uintptr
uregpc(Ureg *u)
{
	return u->pc;
}

uintptr
uregfp(Ureg *u)
{
	return u->bp;
}

void
dumpregs(Ureg *u)
{
	print("torch: ax  %016llx bx  %016llx cx  %016llx dx  %016llx\n", u->ax, u->bx, u->cx, u->dx);
	print("torch: si  %016llx di  %016llx bp  %016llx sp  %016llx\n", u->si, u->di, u->bp, u->sp);
	print("torch: r8  %016llx r9  %016llx r10 %016llx r11 %016llx\n", u->r8, u->r9, u->r10, u->r11);
	print("torch: r12 %016llx r13 %016llx r14 %016llx r15 %016llx\n", u->r12, u->r13, u->r14, u->r15);
	print("torch: pc  %016llx cs  %04llx ss %04llx flags %08llx vector %llu error %#llx\n",
		u->pc, u->cs, u->ss, u->flags, u->type, u->error);
}
