/*
 * archfns.h: what each architecture provides to the portable kernel.
 * Adding a function here means writing it in kernel/x86_64/ and kernel/arm64/.
 */
extern char archname[];			/* "x86_64", "arm64" */
extern uintptr archlowmem;		/* physical memory below this is never allocated */

void		archinit(void);		/* this CPU's traps and tables; called once the console works */
void		archidle(void);		/* turn interrupts on and wait for one, with no gap between; returns with them on */
void		archpause(void);	/* in a loop waiting for another CPU */
void		coherence(void);	/* memory a device shares and its registers: what's before, before what's after */
int		splhi(void);		/* interrupts off; returns what splx needs to put things back */
void		spllo(void);		/* interrupts on */
void		splx(int);
noreturn void	archhalt(void);		/* stop this CPU for good */
void		archexit(int code);	/* leave the virtual machine, if in one that can; else return */
noreturn void	archreset(void);	/* restart the machine, memory kept (a warm reset) */
noreturn void	archstack(void *top, void (*fn)(void));	/* call fn on the stack that ends at top; fn doesn't return */

/*
 * Processes. archinit makes machs[0] this CPU's Mach, which machp returns
 * from then on. setlabel and gotolabel are setjmp and longjmp (port.h,
 * Label); labelinit makes a Label that starts fn on the stack ending at
 * top, as a function that was called and must never return.
 */
Mach*		machp(void);
uintptr		getcallerpc(void);	/* the return address of the function calling it, by its frame pointer */
uintptr*	getfp(void);		/* the caller's frame: its caller's frame pointer, then its return address */
int		setlabel(Label*) __attribute__((returns_twice));
noreturn void	gotolabel(Label*);
void		labelinit(Label*, void *top, void (*fn)(void));

/*
 * The other CPUs (docs/kernel.md, "Many CPUs"). A CPU waiting for another
 * with interrupts off calls tlbpoll as it spins, since the other may be
 * waiting for it to flush its TLB.
 */
void		archcpus(int max);	/* start them, up to max with this one; each gets a Mach and runs schedinit */
void		archresched(int cpu);	/* interrupt it: there's something for it to run, or for its process to see */
void		archstop(void);		/* the other CPUs halt, whatever they're doing, for good */
void		archstopped(void);	/* print where each was, as "torch: " lines */
void		tlbshoot(u64 cpus);	/* each forgets its user mappings if its process's newtlb is set, and all it cached of the kernel's; no ilock held */
void		tlbpoll(void);		/* if another CPU has asked that of this one, do it now */
int		archrandom(u64*);	/* the CPU's own random numbers: 0 if it has none */

/*
 * User mode. A process's user registers are a Ureg at the top of its
 * kernel stack while it's in the kernel (up->ureg). The user's half of the
 * page tables is a cache of its segments: putmmu fills in one page as a
 * fault finds it, flushmmu forgets them all, mmurelease frees the tables.
 */
void		mmuswitch(Proc*);	/* run p's address space and kernel stack on this CPU; nil: the kernel's alone */
int		putmmu(uintptr va, uintptr pa, int prot);	/* for up: Mapwrite, Mapexec; -1 if there's no memory for tables */
void		flushmmu(void);		/* up's user mappings, all gone */
void		mmurelease(Proc*);
noreturn void	touser(Ureg*);		/* to user mode with these registers, by way of uret */
Ureg*		kstackureg(void *top);	/* where a trap from user mode puts the Ureg, on the stack ending at top */
void		uregexec(Ureg*, uintptr entry, uintptr sp, uintptr argc, uintptr argv, uintptr tos);	/* registers for a new program */
void		uregret(Ureg*, long);	/* what a system call returns */
long		uregresult(Ureg*);	/* the register a call's result goes in */
void		forkchild(Proc *child, Ureg*);	/* the child will return to user mode with these, the call returning 0 */
uintptr		pushnote(Ureg*, char *note, uintptr fn);	/* u calls fn(ureg, note) on the user's stack; where the saved Ureg went. error if it can't */
void		popnote(Ureg*, uintptr saved);	/* back to the registers saved there, as the handler left them; error if they're no good */
int		uregkernel(Ureg*);	/* the trap came from kernel mode */
u64		cycles(void);		/* a counter, at cyclefreq */

/*
 * The user's floating point and SIMD registers (docs/abi.md: kept across
 * calls, in their default state at exec). The kernel never uses them, so
 * they're the running process's until it leaves the CPU.
 */
void		fpuinit(Proc*);		/* p's saved state: the default */
void		fpusave(uchar*);	/* the registers, into Fpsize bytes */
void		fpurestore(uchar*);
void		fpureset(void);		/* the registers: the default */
extern u64	cyclefreq;
void		archwaitkey(void);	/* a key pressed, on whatever there is, looked for with no interrupts: at boot */
void		archbreak(void);	/* execute a breakpoint instruction */
void		archillegal(void);	/* execute an undefined instruction */

/*
 * The platform: the hardware's own tables (ACPI on a PC), the interrupt
 * controllers, the clock and the tick, which calls tick() HZ times a second.
 * Called once, with memory up and interrupts off.
 */
void		platforminit(void);
void		archdevices(void);	/* start the drivers nothing enumerates (the PC's UART and i8042); until Dev tables, N3 */
u64		archns(void);		/* nanoseconds since platforminit, from the calibrated counter */
vlong		archrtc(void);		/* the real-time clock: seconds since 1970, or 0 if it can't be read */

/*
 * Call f(ureg, arg) on each interrupt from a source: so far one of the PC's
 * sixteen ISA lines by number. Handlers run with interrupts off. -1 if the
 * line can't be had.
 */
int		intrenable(int irq, void (*f)(Ureg*, void*), void *arg, char *name);

/*
 * The same for a message-signalled interrupt (PCI's MSI and MSI-X), which
 * PCI function p raises by writing data to addr: a new source for each
 * call, whose address and data are put in *addr and *data for the device
 * to be given (port/pci.c's pciintrenable does that). p matters where the
 * controller knows a message by its sender (AArch64's ITS). -1 if there
 * are no more.
 */
int		intrmsi(Pcidev *p, void (*f)(Ureg*, void*), void *arg, char *name, u64 *addr, u32 *data);

/*
 * And for the line PCI device p's pin (0 is INTA#) is wired to, as the
 * firmware says: level triggered, and shared, so f looks whether it was its
 * own device's, and has the device let go of it. -1 if it isn't known.
 */
int		archpciline(Pcidev *p, int pin, void (*f)(Ureg*, void*), void *arg, char *name);

/*
 * A memory window the PCI host bridge decodes, for port/pci.c to place
 * BARs no firmware has placed: kind 0 below 4 GB, 1 above, its bus
 * addresses the same as the CPU's. -1 if there's none, or firmware places
 * them (the PC).
 */
int		pciwindow(int kind, u64 *base, u64 *size);

/*
 * Power. archpower is /dev/power's facts, a line each beginning with #, at
 * most n bytes of them. Turning the machine off is in two parts: the first
 * may wait for other processes (-1: it can't be turned off), the second is
 * when there are none, and returns if it did nothing. The backlight is from
 * 0 to 100; -1 if there's none that's known.
 */
void		archpowerinit(void);	/* in a process, once there can be others */
int		archpower(char *buf, int n);
int		archpoweroffprep(void);
void		archpoweroff(void);
int		archbacklight(void);
int		archsetbacklight(int);

/*
 * What the CPU this runs on is, as /dev/cputype says it: at most n bytes
 * of lines, a fact each, the first its name. archcpuid is the number the hardware
 * knows CPU i (machs[i]) by, as Cpuinfo has it.
 */
int		archcputype(char *buf, int n);
u64		archcpuid(int i);

/*
 * PCI configuration space (port/pci.c does the rest). A function is named
 * by bdf, bus<<8 | device<<3 | function; a register by its offset and
 * width, 1, 2 or 4 bytes, aligned to it. Reading what isn't there (or a
 * register that can't be) gives all ones of that width; writing it does
 * nothing. pciarchinit says how it's reached: 1 through PCI
 * Express's memory-mapped window (4096 bytes a function), 0 through
 * something older (256 bytes), -1 not at all.
 */
int		pciarchinit(void);
u32		pcicfgr(u32 bdf, int off, int width);
void		pcicfgw(u32 bdf, int off, int width, u32 v);

/* Ureg access */
uintptr		uregpc(Ureg*);
uintptr		uregfp(Ureg*);		/* the frame pointer, for backtraces */
void		dumpregs(Ureg*);	/* print them, as "torch: " lines */

/*
 * The kernel's half of the address space (mmu.c). mmuinit replaces the boot
 * path's page tables with ours: the direct map of everything in the memory
 * map at KZERO, the image with its text read-only, nothing yet at VMAP.
 */
void		mmuinit(void);
int		kmap(uintptr va, uintptr pa, usize size, int prot);	/* Mapwrite...; -1 with nothing mapped if there's no memory for tables */
void		kunmap(uintptr va, usize size);
uintptr		kmappa(uintptr va);	/* the physical address va is mapped to, or ~0 */
