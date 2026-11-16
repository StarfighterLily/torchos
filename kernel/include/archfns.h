/*
 * archfns.h: what each architecture provides to the portable kernel.
 * Adding a function here means writing it in kernel/x86_64/ and kernel/arm64/.
 */
extern char archname[];			/* "x86_64", "arm64" */

void		archinit(void);		/* this CPU's traps and tables; called once the console works */
void		archidle(void);		/* wait for an interrupt */
noreturn void	archhalt(void);		/* stop this CPU for good */
void		archexit(int code);	/* leave the virtual machine, if in one that can; else return */
void		archbreak(void);	/* execute a breakpoint instruction */
void		archillegal(void);	/* execute an undefined instruction */

/* Ureg access */
uintptr		uregpc(Ureg*);
uintptr		uregfp(Ureg*);		/* the frame pointer, for backtraces */
void		dumpregs(Ureg*);	/* print them, as "torch: " lines */
