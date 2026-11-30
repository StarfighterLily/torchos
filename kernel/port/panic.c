#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * panic: the kernel can't go on. Say why, show where, and stop.
 *
 * The first line ("panic: ...") is the reason and is the same on every run,
 * so tests compare it. The lines after it (registers, the backtrace) begin
 * "torch: " because their addresses change with every build.
 *
 * The backtrace follows frame pointers, which the kernel is always built
 * with: each frame starts with the caller's frame pointer and the return
 * address, on x86-64 and AArch64 alike.
 */

enum {
	Maxframes = 32,
};

static int panicking;		/* a CPU has */
static int paniccpu, panicdepth;

/* the kernel's symbols, appended by tools/mksyms.py (gen/syms.c) */
extern const u32 nsym;
extern const u64 symaddr[];
extern const u32 symname[];
extern const char symnames[];

int
symindex(uintptr pc)
{
	int lo, hi, mid;

	if(nsym == 0 || pc < symaddr[0] || pc >= (uintptr)etext)
		return -1;
	lo = 0;
	hi = nsym - 1;
	while(lo < hi){
		mid = (lo + hi + 1) / 2;
		if(symaddr[mid] <= pc)
			lo = mid;
		else
			hi = mid - 1;
	}
	return lo;
}

const char*
symbol(u32 i)
{
	return symnames + symname[i];
}

u32
nsymbols(void)
{
	return nsym;
}

/* the function holding pc, and how far in; nil if pc isn't in the kernel's text */
const char*
symlookup(uintptr pc, uintptr *off)
{
	int i;

	i = symindex(pc);
	if(i < 0)
		return nil;
	*off = pc - symaddr[i];
	return symbol(i);
}

static void
printpc(uintptr pc)
{
	const char *name;
	uintptr off;

	name = symlookup(pc, &off);
	if(name != nil)
		print("torch:   %016lx %s+%#lx\n", pc, name, off);
	else
		print("torch:   %016lx\n", pc);
}

void
backtrace(uintptr pc, uintptr fp)
{
	uintptr *f;

	print("torch: backtrace:\n");
	printpc(pc);
	for(int i = 0; i < Maxframes; i++){
		/* a frame must be in the kernel's half, aligned, and above the one before */
		if(fp < KZERO || (fp & 7) != 0)
			break;
		f = (uintptr*)fp;
		if(f[1] == 0)
			break;
		printpc(f[1]);
		if(f[0] <= fp)
			break;
		fp = f[0];
	}
}

static noreturn void
dopanic(Ureg *u, uintptr pc, uintptr fp, const char *fmt, va_list ap)
{
	char buf[256];

	splhi();
	if(__atomic_exchange_n(&panicking, 1, __ATOMIC_ACQ_REL) != 0){
		if(paniccpu != (machs[0] != nil ? m->machno : 0))
			archhalt();	/* another CPU is telling of its own */
		/* a fault while printing a panic: don't make it worse */
		if(panicdepth++ == 0)
			print("panic: panic in panic\n");
		archhalt();
	}
	paniccpu = machs[0] != nil ? m->machno : 0;
	archstop();
	consseize();
	vsnprint(buf, sizeof buf, fmt, ap);
	print("panic: %s\n", buf);
	if(u != nil){
		dumpregs(u);
		pc = uregpc(u);
		fp = uregfp(u);
	}
	backtrace(pc, fp);
	archstopped();
	/*
	 * No tick or process may come to paint it: the screen is painted
	 * now. Last, so that a panic in the painting itself has reached the
	 * serial line whole first.
	 */
	consflush(Csync);

	/* a test wants the machine to end; a person wants to read the screen */
	if(bootarg("test", buf, sizeof buf) != nil)
		archexit(1);
	/* the machine goes on (no test=, or VirtualBox, which can't be left): the line tells a harness the panic is all out */
	print("torch: halted: panic\n");
	archhalt();
}

noreturn void
panic(const char *fmt, ...)
{
	va_list ap;
	uintptr *f;

	/* start from the caller: its pc is our return address, its frame the one saved in ours */
	f = __builtin_frame_address(0);
	va_start(ap, fmt);
	dopanic(nil, f[1], f[0], fmt, ap);
}

/* panic from a trap: u is what was interrupted */
noreturn void
panicureg(Ureg *u, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	dopanic(u, 0, 0, fmt, ap);
}
