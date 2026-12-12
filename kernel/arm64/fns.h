/*
 * fns.h: AArch64's own functions, shared between its files and the
 * drivers of its machines. Nothing in port/ sees this.
 */

/* a system register by its name (or S3_... encoding) */
#define sysrd(r)	({ u64 _v; __asm__ volatile("mrs %0, " #r : "=r"(_v)); _v; })
#define syswr(r, v)	__asm__ volatile("msr " #r ", %0" : : "r"((u64)(v)))
#define isb()		__asm__ volatile("isb" : : : "memory")
#define dsb(o)		__asm__ volatile("dsb " #o : : : "memory")

enum {
	Mpidraff = 0xff00ffffffULL,	/* MPIDR_EL1's affinity fields, 0-2 and 3 (ARM ARM D17.2.101) */

	Maxearly = 4,			/* mappings of devices made before mmuinit */
};

static inline u64
mpidr(void)
{
	return sysrd(mpidr_el1) & Mpidraff;
}

/* dtb.c */
u32	be32(void*);
u64	dtcells(u32*, int);
int	dtbinit(u64 pa);
usize	dtbsize(void);
void*	dtprop(int node, char *name, int *len);
u32	dtpropu32(int node, char *name, u32 def);
char*	dtstr(int node, char *name);
int	dtcompatible(int node, char *compat);
int	dtfind(char *compat, int after);
int	dtnext(int node);
int	dtparent(int node);
int	dtphandle(u32);
int	dtpath(char *path);
int	dtreg(int node, int i, u64 *addr, u64 *size);
int	dttranslate(int bus, u64 *addr);
int	dtintr(int node, int i, int *level);

/* mmu.c */
void*	earlymap(u64 pa, usize size);	/* device memory, before mmuinit and after: the direct map's address */
void	mmucpuinit(void);
void	mmushot(void);

/* arch.c */
void	cpuinit(Mach*);
int	qemuvirt(void);			/* QEMU's virt machine, which has semihosting for its exit */
int	psci(u32 fn, u64 a0, u64 a1, u64 a2);	/* a PSCI call by the firmware's conduit; -1 if there's none */

/* gic.c */
void	gicinit(void);
void	giccpuinit(void);		/* this CPU's part */
int	gicenable(int intid, int level, int cpu);
u32	gicack(void);			/* the interrupt being taken, or Gicspurious */
void	giceoi(u32);
void	gicsgi(int cpu, int sgi);
int	gicsetaff(int cpu, u64 aff);	/* which CPU machno is, for SGIs and routing; -1 if it can't be reached */
u32	gicintid(u32 iar);		/* the interrupt ID in what gicack said */
int	gicversion(void);
u32	gicdtyper(void);
uchar*	gicredist(int cpu, u64 *pa);	/* v3: the CPU's redistributor; nil on v2 */
enum {
	Lpibase	= 8192,			/* the first LPI's ID */
	Nlpi	= 256,			/* LPIs its.c gives out */
	Gicspurious = 1023,
	Sgiresched = 0,			/* software-generated interrupts: there's something to run */
	Sgitlb	= 1,			/* flush the TLB */
	Sgistop	= 2,			/* archstop */
};

/* its.c */
void	msiinit(void);			/* the ITS's or v2m frame's registers, from gicinit */

/* pci.c */
int	pcimsiid(u32 bdf, u64 *id, int *ctl);	/* the DeviceID an MSI controller (*ctl, its node) knows a function by; -1 */

/* timer.c */
void	clockinit(void);
void	clockcpuinit(void);

/* smp.c */
void	smpinit(void);

/* trap.c */
void	trapinit(Mach*);
void	trapstopped(int cpu);
int	vectorenable(int intid, void (*f)(Ureg*, void*), void *arg, char *name);

/* boot-limine.c, boot-linux.c: how the boot path starts another CPU, which calls fn(arg) on the loader's stack and tables; fn nil: it stays where it is */
extern void	(*bootcpustart)(Cpuinfo*, void (*fn)(void*), void *arg);

/* drivers the machine has, started by archdevices */
int	uartkey(void);			/* drivers/pl011.c: a byte came, and is dropped */
void	uartintr(void);			/* take input by interrupt */
vlong	pl031read(void);		/* drivers/pl031.c */
