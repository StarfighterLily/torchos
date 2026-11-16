/*
 * archfns.h: what each architecture provides to the portable kernel.
 * Adding a function here means writing it in kernel/x86_64/ and kernel/arm64/.
 */
extern char archname[];			/* "x86_64", "arm64" */
extern uintptr archlowmem;		/* physical memory below this is never allocated */

void		archinit(void);		/* this CPU's traps and tables; called once the console works */
void		archidle(void);		/* turn interrupts on and wait for one, with no gap between; returns with them on */
int		splhi(void);		/* interrupts off; returns what splx needs to put things back */
void		spllo(void);		/* interrupts on */
void		splx(int);
noreturn void	archhalt(void);		/* stop this CPU for good */
void		archexit(int code);	/* leave the virtual machine, if in one that can; else return */
noreturn void	archreset(void);	/* restart the machine, memory kept (a warm reset) */
noreturn void	archstack(void *top, void (*fn)(void));	/* call fn on the stack that ends at top; fn doesn't return */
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
