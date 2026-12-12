#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "fns.h"
#include "error.h"

extern int stopping;		/* smp.c */

/*
 * Exceptions (ARM ARM D1.10, "Exception entry"). entry.S saves the
 * registers and calls trap with the vector's kind: an IRQ is the GIC's,
 * whose acknowledge register says which interrupt; a synchronous exception
 * is a system call, a fault or a mistake, as ESR_EL1's class says, with
 * FAR_EL1 the address for an abort. FIQs aren't used, and an SError is
 * the hardware's report of something gone wrong: both panic.
 *
 * Interrupts are by GIC interrupt ID: each has a list of handlers
 * (vectorenable; for a device's, intrenable; for a message's, its.c's
 * intrmsi), called with interrupts off.
 */

typedef struct Vctl Vctl;
struct Vctl {
	Vctl	*next;
	void	(*f)(Ureg*, void*);
	void	*arg;
	char	*name;
};

enum {
	Nintid	= 1020,
	Tbad	= 0x100,	/* entry.S: a vector that should never be taken */
	Tovf	= 0x200,	/* entry.S: the kernel's stack ran into its guard page; this is another */

	/* a data or instruction abort's fault status (ISS bits 5:0), by its top four bits */
	Fsctrans = 0x04,	/* translation fault, levels 0-3 */
	Fscaccess = 0x08,	/* access flag fault */
	Fscperm	= 0x0c,		/* permission fault */
	Esrwnr	= 1<<6,		/* a data abort's: a write */
};

static Vctl *vctl[Nintid + Nlpi];	/* by ID, then the LPIs its.c gives out */

/* where an interrupt ID's handlers are in vctl; -1 if nowhere */
static int
vindex(u32 id)
{
	if(id < Nintid)
		return id;
	if(id >= Lpibase && id < Lpibase + Nlpi)
		return Nintid + (id - Lpibase);
	return -1;
}

typedef struct Cpu Cpu;
struct Cpu {
	uintptr	stoppc;
	char	*stopname;
};
static Cpu cpus[Maxmach];

void
trapinit(Mach *mp)
{
	mp->arch = &cpus[mp->machno];
}

int
vectorenable(int intid, void (*f)(Ureg*, void*), void *arg, char *name)
{
	static Lock lk;
	Vctl *c;
	int i;

	if(intid < 0 || (i = vindex(intid)) < 0)
		return -1;
	c = malloc(sizeof *c);
	if(c == nil)
		return -1;
	c->f = f;
	c->arg = arg;
	c->name = name;
	ilock(&lk);
	c->next = vctl[i];
	__atomic_store_n(&vctl[i], c, __ATOMIC_RELEASE);
	iunlock(&lk);
	return 0;
}

/* a device's interrupt by its GIC ID, level triggered, to the first CPU */
int
intrenable(int irq, void (*f)(Ureg*, void*), void *arg, char *name)
{
	if(vectorenable(irq, f, arg, name) < 0)
		return -1;
	return gicenable(irq, 1, 0);
}

static void
intr(Ureg *u)
{
	static int complained;
	Vctl *c;
	u32 iar, id;
	int i;

	iar = gicack();
	id = gicintid(iar);
	if((i = vindex(id)) < 0)
		return;		/* spurious (1020-1023): the cause went away */
	m->intr++;
	randominput(cycles());
	m->intrlevel++;
	for(c = vctl[i]; c != nil; c = c->next)
		c->f(u, c->arg);
	m->intrlevel--;
	giceoi(iar);
	if(vctl[i] == nil && complained++ < 8)
		print("torch: interrupt %u, which nothing asked for\n", id);
}

/* archstop's SGI: this CPU goes no further */
static noreturn void
stopped(Ureg *u)
{
	Cpu *c;

	c = m->arch;
	c->stoppc = u->pc;
	c->stopname = up != nil ? up->name : "nothing";
	archhalt();
}

void
trapstopped(int cpu)
{
	Cpu *c;
	const char *name;
	uintptr off;

	c = &cpus[cpu];
	if(c->stopname == nil){
		print("torch: cpu %d: didn't stop (its interrupts may have been off)\n", cpu);
		return;
	}
	name = symlookup(c->stoppc, &off);
	print("torch: cpu %d: running %s, at %016lx %s\n", cpu, c->stopname, c->stoppc, name != nil ? name : "in user mode");
}

void
stopintr(Ureg *u, void *arg)
{
	USED(arg);
	if(stopping)
		stopped(u);
}

static int
isfault(u64 esr)
{
	int fsc;

	fsc = esr & 0x3c;
	return fsc == Fsctrans || fsc == Fscaccess || fsc == Fscperm;
}

/* a page fault at a user address, from user mode or the kernel's touching it: 0 if it was made good */
static int
userfault(Ureg *u, u64 addr, int write, int exec)
{
	int r;

	if(up == nil || up->kp || addr >= USTKTOP)
		return Fbad;
	if(!(u->psr & PsrI))
		spllo();
	m->faults++;
	r = fault(addr, write, exec);
	if((u->psr & Psrmode) != Psrel0)
		splhi();
	return r;
}

static char*
excname(int ec)
{
	switch(ec){
	case Ecunknown:
	case Ecsys:
		return "illegal instruction";
	case Ecpcalign:
	case Ecspalign:
		return "alignment";
	case Ecfp:
		return "fpu error";
	case Ecbrk:
		return "breakpoint";
	}
	return nil;
}

/* a trap from user mode that isn't a call, or a fault made good: a note (docs/abi.md, "Notes") */
static void
usertrap(Ureg *u, int ec, u64 addr)
{
	char note[ERRMAX];
	int r, write, exec;
	char *name;

	if((ec == Ecdabtlow || ec == Eciabtlow) && isfault(u->esr)){
		exec = ec == Eciabtlow;
		write = !exec && (u->esr & Esrwnr);
		r = userfault(u, addr, write, exec);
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
				exec ? "exec" : write ? "write" : "read", addr, u->pc);
		}
	}else if(ec == Ecdabtlow || ec == Eciabtlow)
		snprint(note, sizeof note, "sys: trap: fault %s addr=%#llx pc=%#llx",
			ec == Eciabtlow ? "exec" : u->esr & Esrwnr ? "write" : "read", addr, u->pc);
	else if((name = excname(ec)) != nil){
		snprint(note, sizeof note, "sys: trap: %s", name);
		if(ec == Ecbrk)
			u->pc += 4;	/* past it, as x86-64's int3 leaves it: a handler may go on */
	}
	else
		snprint(note, sizeof note, "sys: trap: exception class %#x", ec);
	biglock();
	if(up->notified)
		pexit(note);
	postnote(up, note);
}

/*
 * A system call (docs/abi.md, "Making a call"): svc #0 with the number
 * in x8 and the arguments in x0 to x5; the result in x0.
 */
static void
syscall(Ureg *u)
{
	u64 a[6];

	m->syscalls++;
	spllo();
	for(int i = 0; i < 6; i++)
		a[i] = u->r[i];
	u->r[0] = dosyscall(u->r[8], a);
	uret(u);
}

void
trap(Ureg *u)
{
	u64 addr;
	int user, ec, r;

	if(u->type & Tbad)
		panicureg(u, "trap: an exception by a vector that's never used (kind %llu)", u->type & 3);
	if(u->type & Tovf){
		print("torch: the stack ran into %#llx\n", sysrd(far_el1));
		panicureg(u, "kernel stack overflow");
	}
	user = (u->psr & Psrmode) == Psrel0;
	if(user)
		up->ureg = u;
	switch(u->type){
	case Tirq:
		intr(u);
		if(user)
			uret(u);
		return;
	case Tfiq:
		panicureg(u, "trap: fiq");
	case Terror:
		panicureg(u, "trap: serror, esr %#llx", u->esr);
	}
	ec = u->esr >> 26 & 0x3f;
	addr = sysrd(far_el1);
	if(user){
		if(ec == Ecsvc){
			syscall(u);
			return;
		}
		spllo();
		usertrap(u, ec, addr);
		uret(u);
		return;
	}
	switch(ec){
	case Ecbrk:
		print("trap: breakpoint\n");
		u->pc += 4;		/* brk leaves the pc on itself */
		return;
	case Ecdabt:
		if(!isfault(u->esr))
			break;
		/* the kernel touching user memory for a call: as x86-64's trap.c */
		if(addr < USTKTOP && up != nil && !up->kp && m->intrlevel == 0 && up->nerrlab > 0 && m->nilock == 0){
			r = seg(up, addr) != nil ? userfault(u, addr, (u->esr & Esrwnr) != 0, 0) : Fbad;
			if(r == 0)
				return;
			spllo();
			if(r == Fstacklimit)
				errorf("limit mem %llu reached", memlimit(up));
			error(r == Fbad ? Ebadaddr : Enomem);
		}
		panicureg(u, "fault %s addr=%#llx", u->esr & Esrwnr ? "write" : "read", addr);
	case Eciabt:
		panicureg(u, "fault exec addr=%#llx", addr);
	}
	if(excname(ec) != nil)
		panicureg(u, "trap: %s", excname(ec));
	panicureg(u, "trap: exception class %#x, esr %#llx far %#llx", ec, u->esr, addr);
}

noreturn void gouser(Ureg*);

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
	u->r[0] = argc;
	u->r[1] = argv;
	u->r[2] = tos;
	u->psr = Psrel0;
}

void
uregret(Ureg *u, long r)
{
	u->r[0] = r;
}

long
uregresult(Ureg *u)
{
	return u->r[0];
}

int
uregkernel(Ureg *u)
{
	return (u->psr & Psrmode) != Psrel0;
}

/*
 * Notes (docs/abi.md, "Notes"): the Ureg and the note's text go on the
 * user's stack (AArch64 has no red zone below sp), and the handler is
 * called with x0 the Ureg, x1 the note, and a link register of 0.
 */
uintptr
pushnote(Ureg *u, char *note, uintptr fn)
{
	uintptr sp, ureg, n;

	if(fn >= USTKTOP)
		error(Ebadaddr);
	sp = (u->sp - sizeof(Ureg)) & ~(uintptr)15;
	ureg = sp;
	sp -= NOTEMAX;
	n = sp;
	sp &= ~(uintptr)15;
	if(sp > u->sp)
		error(Ebadaddr);
	validaddr(sp, u->sp - sp, 1);
	memmove((void*)ureg, u, sizeof(Ureg));
	kstrcpy((char*)n, note, NOTEMAX);
	u->r[0] = ureg;
	u->r[1] = n;
	u->r[30] = 0;
	u->r[29] = 0;
	u->pc = fn;
	u->sp = sp;
	return ureg;
}

void
popnote(Ureg *u, uintptr saved)
{
	Ureg nu;

	validaddr(saved, sizeof(Ureg), 0);
	memmove(&nu, (void*)saved, sizeof nu);
	if(nu.pc >= USTKTOP || nu.sp >= USTKTOP + PGSIZE)
		error(Ebadaddr);
	nu.psr = (u->psr & ~Psrnzcv) | (nu.psr & Psrnzcv);
	nu.type = u->type;
	nu.esr = u->esr;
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

void
forkchild(Proc *p, Ureg *u)
{
	Ureg *cu;

	cu = (Ureg*)((uintptr)p->kstack - sizeof(Ureg));
	*cu = *u;
	cu->r[0] = 0;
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
	return u->r[29];
}

void
dumpregs(Ureg *u)
{
	for(int i = 0; i < 28; i += 4)
		print("torch: x%-2d %016llx x%-2d %016llx x%-2d %016llx x%-2d %016llx\n",
			i, u->r[i], i+1, u->r[i+1], i+2, u->r[i+2], i+3, u->r[i+3]);
	print("torch: x28 %016llx fp  %016llx lr  %016llx sp  %016llx\n", u->r[28], u->r[29], u->r[30], u->sp);
	print("torch: pc  %016llx psr %08llx esr %08llx far %016llx kind %llu\n", u->pc, u->psr, u->esr, sysrd(far_el1), u->type);
}
