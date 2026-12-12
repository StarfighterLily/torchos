#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"
#include "error.h"

extern int stopping;		/* smp.c */

/*
 * Segments, the task state, and traps.
 *
 * Long mode uses segments for almost nothing, but the CPU still wants a GDT
 * with code and data descriptors for each privilege level, and a TSS to say
 * which stack to take when a trap arrives: the kernel stack of the process
 * that was in user mode (rsp0), or one of the spare stacks below for the
 * traps that mustn't trust the stack they interrupt.
 *
 * Vectors from 32 up are interrupts: each has a list of handlers
 * (vectorenable; for a device's line, intrenable), called with interrupts
 * off, after which the local APIC is told the interrupt is over.
 *
 * The GDT, the TSS and the spare stacks are each CPU's own, in its Cpu
 * (m->arch); the IDT is one for all of them.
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
	Flagsif	= 1<<9,
};

typedef struct Vctl Vctl;
struct Vctl {
	Vctl	*next;
	void	(*f)(Ureg*, void*);
	void	*arg;
	char	*name;
};

static Vctl *vctl[256];
static int newvector(void);

extern uchar trapstubs[];
void gdtload(Tabptr*, u64 cs, u64 ds);
noreturn void gouser(Ureg*);

typedef struct Cpu Cpu;
struct Cpu {
	uchar	iststack[2][Iststack];	/* first: malloc's blocks this size are pages */
	u64	gdt[7];
	Tss	tss;
	uintptr	stoppc;		/* where archstop found it */
	char	*stopname;	/* and running what */
};
#define CPU(mp)	((Cpu*)(mp)->arch)

static Cpu cpu0 __attribute__((aligned(16)));
usize cpusize = sizeof(Cpu);

static Gate idt[256];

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

static void
idtinit(void)
{
	u64 base;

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
	idt[Vbreak].type = Intgate | 0x60;	/* int3 may be used from user mode (DPL 3) */
}

/* on the CPU whose Mach mp is; the first's has no Cpu of its own yet, and it makes the IDT */
void
trapinit(Mach *mp)
{
	Tabptr p;
	u64 base, *gdt;
	Tss *tss;

	if(mp->arch == nil){
		mp->arch = &cpu0;
		idtinit();
	}
	gdt = CPU(mp)->gdt;
	tss = &CPU(mp)->tss;
	gdt[Kcs>>3] = 0x00af9a000000ffffULL;	/* code, 64-bit, ring 0 */
	gdt[Kds>>3] = 0x00cf92000000ffffULL;	/* data, ring 0 */
	gdt[Uds>>3] = 0x00cff2000000ffffULL;	/* data, ring 3 */
	gdt[Ucs>>3] = 0x00affa000000ffffULL;	/* code, 64-bit, ring 3 */

	tss->ist[Istdouble-1] = (uintptr)CPU(mp)->iststack[0] + Iststack;
	tss->ist[Istnmi-1] = (uintptr)CPU(mp)->iststack[1] + Iststack;
	tss->iomap = sizeof *tss;			/* no I/O permission map */
	base = (uintptr)tss;
	gdt[Tsssel>>3] = (sizeof *tss - 1) | (base & 0xffffff) << 16 | 0x89ULL << 40 | (base >> 24 & 0xff) << 56;
	gdt[(Tsssel>>3) + 1] = base >> 32;

	p.limit = sizeof CPU(mp)->gdt - 1;
	p.base = (uintptr)gdt;
	gdtload(&p, Kcs, Kds);
	__asm__ volatile("ltr %w0" : : "r"((u16)Tsssel));

	p.limit = sizeof idt - 1;
	p.base = (uintptr)idt;
	__asm__ volatile("lidt %0" : : "m"(p));
}

int
vectorenable(int v, void (*f)(Ureg*, void*), void *arg, char *name)
{
	static Lock lk;
	Vctl *c;

	c = malloc(sizeof *c);
	if(c == nil)
		return -1;
	c->f = f;
	c->arg = arg;
	c->name = name;
	ilock(&lk);
	c->next = vctl[v];
	__atomic_store_n(&vctl[v], c, __ATOMIC_RELEASE);	/* whole, for a CPU that's in intr */
	iunlock(&lk);
	return 0;
}

int
intrenable(int irq, void (*f)(Ureg*, void*), void *arg, char *name)
{
	if(irq < 0 || irq >= Nisa || vectorenable(Virq + irq, f, arg, name) < 0)
		return -1;
	return ioapicenable(irq, Virq + irq);
}

/*
 * The machine's interrupt lines by their numbers among all of them (GSIs),
 * for PCI's pins: the first sixteen have their vectors, and each of the
 * rest is given one when a device is first found on it. A line is shared
 * by as many devices as are wired to it, each of whose handlers looks
 * whether it was its own. One that nobody answers for would interrupt for
 * ever: it's masked, and its handlers called at each tick instead.
 */
enum {
	Nline	= 32,
	Storm	= 100000,	/* a second: more than any device's */
};
static struct Iline {
	u32	gsi;
	int	v;
	int	masked;
	u32	ticks, n;	/* when a second of counting began, and how many since */
	u64	busy;		/* and cycles spent on them */
} lines[Nline];
static int nline, nmasked;

int
gsienable(u32 gsi, int level, int low, void (*f)(Ureg*, void*), void *arg, char *name)
{
	static Lock lk;
	struct Iline *l;
	int irq, v, isnew;

	isnew = 0;
	ilock(&lk);
	for(l = lines; l < lines + nline && l->gsi != gsi; l++)
		;
	if(l == lines + nline){
		/* a line that's an ISA interrupt's has its vector */
		for(irq = 0; irq < Nisa && acpi.isa[irq].gsi != gsi; irq++)
			;
		if(nline == Nline || (v = irq < Nisa ? Virq + irq : newvector()) < 0){
			iunlock(&lk);
			return -1;
		}
		isnew = 1;
		l->gsi = gsi;
		l->v = v;
		nline++;
	}
	v = l->v;
	iunlock(&lk);
	if(vectorenable(v, f, arg, name) < 0)
		return -1;
	return isnew ? ioapicline(gsi, level, low, v) : 0;
}

int
scienable(int irq, void (*f)(Ureg*, void*), void *arg, char *name)
{
	int level, low;
	u32 gsi;

	gsi = ioapicsci(irq, &level, &low);
	return gsienable(gsi, level, low, f, arg, name);
}

/* at an interrupt on a line's vector, all of whose handlers have been called */
static void
stormy(int v, u64 took)
{
	struct Iline *l;

	for(l = lines; l < lines + nline; l++)
		if(l->v == v){
			if((u32)(m->ticks - l->ticks) >= HZ){
				l->ticks = m->ticks;
				l->n = 0;
				l->busy = 0;
			}
			l->n++;
			l->busy += took;
			if(!l->masked && (l->n >= Storm || l->busy > cyclefreq/5*2)){
				ioapicmask(l->gsi);
				l->masked = 1;
				nmasked++;
				print("torch: interrupt line %u won't stop: masked\n", l->gsi);
			}
			return;
		}
}

void
linepoll(Ureg *u)
{
	struct Iline *l;
	Vctl *c;

	if(nmasked == 0)
		return;
	for(l = lines; l < lines + nline; l++)
		if(l->masked)
			for(c = vctl[l->v]; c != nil; c = c->next)
				c->f(u, c->arg);
}

static Lock vecl;

/* one of those devices are given; -1 when they've run out */
static int
newvector(void)
{
	static int next = Vmsi;
	int v;

	ilock(&vecl);
	v = next;
	if(v < Vtimer)
		next++;
	iunlock(&vecl);
	return v < Vtimer ? v : -1;
}

/*
 * A vector of its own for a message-signalled interrupt, delivered to this
 * CPU's local APIC: the device writes *data to *addr (Intel SDM vol. 3,
 * 11.11: the address is 0xFEE, the destination's APIC ID and physical
 * destination mode; the data is the vector, fixed delivery, edge triggered).
 * Vectors are never given back: a driver keeps its device until the machine
 * ends. -1 if they've run out, or the APIC ID needs more than the eight
 * bits the address has room for (an x2APIC's can; interrupt remapping is
 * the way past that).
 */
int
intrmsi(Pcidev *p, void (*f)(Ureg*, void*), void *arg, char *name, u64 *addr, u32 *data)
{
	u32 id;
	int v;

	USED(p);		/* the local APIC doesn't care who sends */
	id = lapicid();
	if(id > 0xff || (v = newvector()) < 0)
		return -1;
	if(vectorenable(v, f, arg, name) < 0)
		return -1;		/* the vector is lost: there was no memory for its handler */
	*addr = 0xfee00000 | id << 12;
	*data = v;
	return 0;
}

static void
intr(Ureg *u)
{
	static int complained;
	Vctl *c;
	u64 t;
	int v;

	v = u->type;
	m->intr++;
	randominput(cycles());
	/*
	 * Spurious interrupts: a controller raised its line to the CPU and
	 * the cause went away first. The 8259s (all masked) deliver theirs
	 * on their lines 7 and 15; the local APIC has a vector for its own
	 * and wants no end-of-interrupt for it (SDM vol. 3, 11.9).
	 */
	if((v >= Vpic && v < Vpic + 16) || v == Vspurious)
		return;
	m->intrlevel++;
	t = rdtsc();
	for(c = vctl[v]; c != nil; c = c->next)
		c->f(u, c->arg);
	m->intrlevel--;
	if(v < Vtimer)
		stormy(v, rdtsc() - t);
	if(vctl[v] == nil && complained++ < 8)
		print("torch: interrupt on vector %d, which nothing asked for\n", v);
	lapiceoi();
}

void
tssrsp0(uintptr sp)
{
	CPU(m)->tss.rsp[0] = sp;
}

/*
 * archstop's NMI: this CPU goes no further. It may have come between
 * swapgs and the way in or out, so m isn't to be trusted: which CPU this
 * is, its APIC says.
 */
static noreturn void
stopped(Ureg *u)
{
	Mach *mp;

	mp = machbyapic(lapicid());
	if(mp != nil){
		CPU(mp)->stoppc = u->pc;
		CPU(mp)->stopname = mp->proc != nil ? mp->proc->name : "nothing";
	}
	archhalt();
}

void
trapstopped(int cpu)
{
	Cpu *c;
	const char *name;
	uintptr off;

	c = CPU(machs[cpu]);
	if(c->stopname == nil){
		print("torch: cpu %d: didn't stop\n", cpu);
		return;
	}
	name = symlookup(c->stoppc, &off);
	print("torch: cpu %d: running %s, at %016lx %s\n", cpu, c->stopname, c->stoppc, name != nil ? name : "in user mode");
}

/*
 * A page fault at a user address: from user mode, or from the kernel
 * touching user memory for a system call (validaddr has checked that it's
 * in a segment). 0 if it was made good.
 */
static int
userfault(Ureg *u, u64 addr)
{
	int r;

	if(up == nil || up->kp || addr >= USTKTOP)
		return Fbad;
	if(u->flags & Flagsif)
		spllo();		/* fault may sleep for memory */
	m->faults++;
	r = fault(addr, (u->error & 2) != 0, (u->error & 0x10) != 0);
	if((u->cs & 3) == 0)
		splhi();
	return r;
}

/*
 * A trap from user mode that isn't an interrupt or a fault made good: the
 * process is told with a note (docs/abi.md, "Notes").
 */
static void
usertrap(Ureg *u, u64 addr)
{
	char note[ERRMAX];
	int r;

	switch(u->type){
	case Vpage:
		r = userfault(u, addr);		/* without the big lock: most need nothing it guards */
		if(r == 0)
			return;
		switch(r){
		case Fstack:
			snprint(note, sizeof note, "sys: out of memory: stack");
			break;
		case Fstacklimit:
			snprint(note, sizeof note, "sys: limit mem reached: stack");
			break;
		case Fnomem:
			snprint(note, sizeof note, "sys: out of memory: fault addr=%#llx pc=%#llx", addr, u->pc);
			break;
		default:
			snprint(note, sizeof note, "sys: trap: fault %s addr=%#llx pc=%#llx",
				(u->error & 0x10) ? "exec" : (u->error & 2) ? "write" : "read", addr, u->pc);
		}
		break;
	default:
		if(excname[u->type] != nil)
			snprint(note, sizeof note, "sys: trap: %s", excname[u->type]);
		else
			snprint(note, sizeof note, "sys: trap: vector %llu", u->type);
	}
	biglock();
	if(up->notified)
		pexit(note);		/* a fault in the handler: no second chance */
	postnote(up, note);
}

/*
 * Every trap arrives here from entry.S with the interrupted registers in u.
 * Returning resumes what was interrupted, by way of uret if that is user
 * mode. A fault in the kernel is a panic, except one at a user address
 * that the process's segments make good.
 */
void
trap(Ureg *u)
{
	u64 addr;
	int user, r;

	if(u->type == Vnmi && stopping)
		stopped(u);
	user = (u->cs & 3) != 0;
	if(user)
		up->ureg = u;
	/*
	 * Back to user mode, interrupts stay off from the end of uret to
	 * iretq: the GS swap must not be interrupted.
	 */
	if(u->type >= Nexception){
		intr(u);
		if(user)
			uret(u);
		return;
	}
	if(user){
		addr = u->type == Vpage ? getcr2() : 0;
		spllo();
		usertrap(u, addr);
		uret(u);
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
		/*
		 * The kernel touching user memory for a system call: a data
		 * access, not at interrupt level, in one of the process's
		 * segments (which validaddr checked; but a process sharing the
		 * segment whole may have shrunk it since, while this call
		 * slept). If the page can't be had the call fails. Anything
		 * else is the kernel's own mistake.
		 */
		addr = getcr2();
		if(addr < USTKTOP && up != nil && !up->kp && !(u->error & 0x10) && m->intrlevel == 0
		&& up->nerrlab > 0 && m->nilock == 0){
			r = seg(up, addr) != nil ? userfault(u, addr) : Fbad;
			if(r == 0)
				return;
			spllo();
			if(r == Fstacklimit)
				errorf("limit mem %llu reached", memlimit(up));	/* the least around it: the one reached */
			error(r == Fbad ? Ebadaddr : Enomem);
		}
		panicureg(u, "fault %s addr=%#llx", (u->error & 0x10) ? "exec" : (u->error & 2) ? "write" : "read", addr);
	}
	if(u->type < Nexception && excname[u->type] != nil)
		panicureg(u, "trap: %s", excname[u->type]);
	panicureg(u, "trap: unexpected vector %llu", u->type);
}

/*
 * A system call, from entry.S's syscallentry: the number in ax, the
 * arguments in di si dx r10 r8 r9 (docs/abi.md, "Making a call").
 */
void
syscall(Ureg *u)
{
	u64 a[6];

	up->ureg = u;
	m->syscalls++;
	spllo();
	a[0] = u->di;
	a[1] = u->si;
	a[2] = u->dx;
	a[3] = u->r10;
	a[4] = u->r8;
	a[5] = u->r9;
	u->ax = dosyscall(u->ax, a);	/* the whole of rax: 0x100000001 is not open */
	uret(u);
}

/* a process's first way out to user mode, or exec's of process 1: as any other's, by way of uret */
void
touser(Ureg *u)
{
	uret(u);
	gouser(u);
}

void
uregexec(Ureg *u, uintptr entry, uintptr sp, uintptr argc, uintptr argv, uintptr tos)
{
	memset(u, 0, sizeof *u);
	u->pc = entry;
	u->sp = sp;
	u->di = argc;
	u->si = argv;
	u->dx = tos;
	u->cs = Ucs;
	u->ss = Uds;
	u->flags = Flagsif;
}

void
uregret(Ureg *u, long r)
{
	u->ax = r;
}

long
uregresult(Ureg *u)
{
	return u->ax;
}

int
uregkernel(Ureg *u)
{
	return (u->cs & 3) == 0;
}

/*
 * Notes (docs/abi.md, "Notes"): the user's registers and the note's text
 * go on the user's stack, past the 128 bytes below sp that compiled code
 * may be using, and the handler is called with a return address of 0.
 */
uintptr
pushnote(Ureg *u, char *note, uintptr fn)
{
	uintptr sp, ureg, n;

	if(fn >= USTKTOP)
		error(Ebadaddr);
	sp = u->sp - 128;
	sp = (sp - sizeof(Ureg)) & ~(uintptr)15;
	ureg = sp;
	sp -= NOTEMAX;
	n = sp;
	sp = (sp & ~(uintptr)15) - 8;
	if(sp > u->sp)
		error(Ebadaddr);		/* wrapped round */
	validaddr(sp, u->sp - sp, 1);
	memmove((void*)ureg, u, sizeof(Ureg));
	kstrcpy((char*)n, note, NOTEMAX);
	*(u64*)sp = 0;
	u->di = ureg;
	u->si = n;
	u->pc = fn;
	u->sp = sp;
	return ureg;
}

enum {
	Flagsuser = 0xcd5,	/* carry, parity, adjust, zero, sign, direction, overflow: the handler may change these */
};

void
popnote(Ureg *u, uintptr saved)
{
	Ureg nu;

	validaddr(saved, sizeof(Ureg), 0);
	memmove(&nu, (void*)saved, sizeof nu);
	/* an address iretq can't return to would fault in the kernel: refuse it here */
	if(nu.pc >= USTKTOP || nu.sp >= USTKTOP + PGSIZE)
		error(Ebadaddr);
	nu.flags = (u->flags & ~Flagsuser) | (nu.flags & Flagsuser);
	nu.cs = u->cs;
	nu.ss = u->ss;
	nu.type = u->type;
	nu.error = u->error;
	*u = nu;
}

Ureg*
kstackureg(void *top)
{
	return (Ureg*)((uintptr)top - sizeof(Ureg));
}

static void
forkret(void)
{
	touser(up->ureg);
}

/* the child's registers at the top of its kernel stack, and its first switch going straight to them */
void
forkchild(Proc *p, Ureg *u)
{
	Ureg *cu;

	cu = (Ureg*)((uintptr)p->kstack - sizeof(Ureg));
	*cu = *u;
	cu->ax = 0;
	p->ureg = cu;
	labelinit(&p->sched, cu, forkret);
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
