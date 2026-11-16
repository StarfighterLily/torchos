/*
 * archfns.h: what each architecture provides to the portable kernel.
 * Adding a function here means writing it in kernel/x86_64/ and kernel/arm64/.
 */
extern char archname[];			/* "x86_64", "arm64" */
extern uintptr archlowmem;		/* physical memory below this is never allocated */

void		archinit(void);		/* this CPU's traps and tables; called once the console works */
void		archidle(void);		/* wait for an interrupt */
noreturn void	archhalt(void);		/* stop this CPU for good */
void		archexit(int code);	/* leave the virtual machine, if in one that can; else return */
noreturn void	archreset(void);	/* restart the machine, memory kept (a warm reset) */
noreturn void	archstack(void *top, void (*fn)(void));	/* call fn on the stack that ends at top; fn doesn't return */
void		archbreak(void);	/* execute a breakpoint instruction */
void		archillegal(void);	/* execute an undefined instruction */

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
