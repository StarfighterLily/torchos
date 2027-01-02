/*
 * fns.h: AArch64's own functions, shared between its files and the
 * drivers of its machines. Nothing in port/ sees this.
 */

/*
 * A system register by its name, and the barriers: each a function of
 * cpu.S's, since the kernel has no inline assembly (design.md D18). A
 * register not listed here is added to both.
 */
#define sysrd(r)	sysrd_##r()
#define syswr(r, v)	syswr_##r(v)
#define dsb(o)		dsb_##o()
u64	sysrd_cntfrq_el0(void);
u64	sysrd_cntkctl_el1(void);
u64	sysrd_cntv_cval_el0(void);
u64	sysrd_cntvct_el0(void);
u64	sysrd_ctr_el0(void);
u64	sysrd_far_el1(void);
u64	sysrd_icc_ctlr_el1(void);
u64	sysrd_icc_iar1_el1(void);
u64	sysrd_icc_sre_el1(void);
u64	sysrd_id_aa64mmfr0_el1(void);
u64	sysrd_mair_el1(void);
u64	sysrd_mpidr_el1(void);
u64	sysrd_midr_el1(void);
u64	sysrd_id_aa64isar0_el1(void);
u64	sysrd_id_aa64pfr0_el1(void);
u64	sysrd_sctlr_el1(void);
u64	sysrd_tcr_el1(void);
u64	sysrd_ttbr0_el1(void);
u64	sysrd_ttbr1_el1(void);
void	syswr_cntkctl_el1(u64);
void	syswr_cntv_ctl_el0(u64);
void	syswr_cntv_cval_el0(u64);
void	syswr_icc_bpr1_el1(u64);
void	syswr_icc_ctlr_el1(u64);
void	syswr_icc_eoir1_el1(u64);
void	syswr_icc_igrpen1_el1(u64);
void	syswr_icc_pmr_el1(u64);
void	syswr_icc_sgi1r_el1(u64);
void	syswr_icc_sre_el1(u64);
void	syswr_tpidr_el1(u64);
void	syswr_ttbr0_el1(u64);
void	syswr_vbar_el1(u64);
void	isb(void);
void	fpuon(void);		/* FP and SIMD usable at EL1: each CPU's first thing (entry.S, head.S) */
void	dsb_sy(void);
void	dsb_ish(void);
void	dsb_ishst(void);
void	dsb_nsh(void);

/* cpu.S's others */
void	tlbiall(void);		/* every translation this CPU cached */
void	tlbiasid0(void);	/* ASID 0's */
void	tlbiva(u64 pn);		/* a page's in every ASID: pn is its address's page number, 44 bits */
void	tlbivale(u64 pn);	/* the same, its last level only */
void	dccivac(uintptr);	/* a line of the data cache cleaned and invalidated to the point of coherence */
void	dccvau(uintptr);	/* cleaned to the point of unification */
void	icivau(uintptr);	/* a line of the instruction cache invalidated */
void	icialluis(void);	/* all of it, on every CPU */
int	rndr64(u64 *v);		/* RNDR: 1 if v is good */
void	semihost(u32 op, void *block);
u64	hvccall(u64 fn, u64 a0, u64 a1, u64 a2);	/* PSCI's conduits */
u64	smccall(u64 fn, u64 a0, u64 a1, u64 a2);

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
void	uartintr(void);			/* every line there is, by interrupt, for #t */
vlong	pl031read(void);		/* drivers/pl031.c */
