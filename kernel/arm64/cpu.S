/*
 * cpu.S: the instructions C has no word for, each a function (fns.h,
 * archfns.h). The kernel has no inline assembly, since cproc, which
 * builds it too, has none (design.md D18), as Plan 9's kernels have none.
 * Each is a leaf, called by the AAPCS64: arguments in x0-x7, the result
 * in x0; x19-x29 kept.
 * Those that can trap (a register a CPU hasn't, memory that isn't
 * there, the traps on purpose) keep a frame record, so that a panic's
 * backtrace names the function that called them (panic.c walks x29 from
 * the trap's).
 */

.text

/*
 * The caller's frame (archfns.h): every function the kernel has keeps one
 * (clang's -fno-omit-frame-pointer; QBE's always), x29 at its caller's
 * x29 and, above that, its return address. These, leaves with no frame
 * of their own, see the caller's x29 as it is.
 */
.globl getcallerpc
getcallerpc:
	ldr x0, [x29, #8]
	ret

.globl getfp
getfp:
	mov x0, x29
	ret

/* the system registers the kernel reads and writes: sysrd(r) is sysrd_r(), syswr(r, v) syswr_r(v) (fns.h) */
.globl sysrd_cntfrq_el0
sysrd_cntfrq_el0:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, cntfrq_el0
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_cntkctl_el1
sysrd_cntkctl_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, cntkctl_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_cntv_cval_el0
sysrd_cntv_cval_el0:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, cntv_cval_el0
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_cntvct_el0
sysrd_cntvct_el0:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, cntvct_el0
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_ctr_el0
sysrd_ctr_el0:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, ctr_el0
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_far_el1
sysrd_far_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, far_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_icc_ctlr_el1
sysrd_icc_ctlr_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, icc_ctlr_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_icc_iar1_el1
sysrd_icc_iar1_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, icc_iar1_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_icc_sre_el1
sysrd_icc_sre_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, icc_sre_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_id_aa64mmfr0_el1
sysrd_id_aa64mmfr0_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, id_aa64mmfr0_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_mair_el1
sysrd_mair_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, mair_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_mpidr_el1
sysrd_mpidr_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, mpidr_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_midr_el1
sysrd_midr_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, midr_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_id_aa64isar0_el1
sysrd_id_aa64isar0_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, id_aa64isar0_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_id_aa64pfr0_el1
sysrd_id_aa64pfr0_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, id_aa64pfr0_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_sctlr_el1
sysrd_sctlr_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, sctlr_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_tcr_el1
sysrd_tcr_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, tcr_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_ttbr0_el1
sysrd_ttbr0_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, ttbr0_el1
	ldp x29, x30, [sp], #16
	ret

.globl sysrd_ttbr1_el1
sysrd_ttbr1_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mrs x0, ttbr1_el1
	ldp x29, x30, [sp], #16
	ret

.globl syswr_cntkctl_el1
syswr_cntkctl_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	msr cntkctl_el1, x0
	ldp x29, x30, [sp], #16
	ret

.globl syswr_cntv_ctl_el0
syswr_cntv_ctl_el0:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	msr cntv_ctl_el0, x0
	ldp x29, x30, [sp], #16
	ret

.globl syswr_cntv_cval_el0
syswr_cntv_cval_el0:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	msr cntv_cval_el0, x0
	ldp x29, x30, [sp], #16
	ret

.globl syswr_icc_bpr1_el1
syswr_icc_bpr1_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	msr icc_bpr1_el1, x0
	ldp x29, x30, [sp], #16
	ret

.globl syswr_icc_ctlr_el1
syswr_icc_ctlr_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	msr icc_ctlr_el1, x0
	ldp x29, x30, [sp], #16
	ret

.globl syswr_icc_eoir1_el1
syswr_icc_eoir1_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	msr icc_eoir1_el1, x0
	ldp x29, x30, [sp], #16
	ret

.globl syswr_icc_igrpen1_el1
syswr_icc_igrpen1_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	msr icc_igrpen1_el1, x0
	ldp x29, x30, [sp], #16
	ret

.globl syswr_icc_pmr_el1
syswr_icc_pmr_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	msr icc_pmr_el1, x0
	ldp x29, x30, [sp], #16
	ret

.globl syswr_icc_sgi1r_el1
syswr_icc_sgi1r_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	msr icc_sgi1r_el1, x0
	ldp x29, x30, [sp], #16
	ret

.globl syswr_icc_sre_el1
syswr_icc_sre_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	msr icc_sre_el1, x0
	ldp x29, x30, [sp], #16
	ret

.globl syswr_tpidr_el1
syswr_tpidr_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	msr tpidr_el1, x0
	ldp x29, x30, [sp], #16
	ret

.globl syswr_ttbr0_el1
syswr_ttbr0_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	msr ttbr0_el1, x0
	ldp x29, x30, [sp], #16
	ret

.globl syswr_vbar_el1
syswr_vbar_el1:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	msr vbar_el1, x0
	ldp x29, x30, [sp], #16
	ret

/* barriers: isb(), and dsb(o) is dsb_o() (fns.h; ARM ARM B2.3.11) */
.globl isb
isb:
	isb
	ret

.globl dsb_sy
dsb_sy:
	dsb sy
	ret

.globl dsb_ish
dsb_ish:
	dsb ish
	ret

.globl dsb_ishst
dsb_ishst:
	dsb ishst
	ret

.globl dsb_nsh
dsb_nsh:
	dsb nsh
	ret

/* the TLB: everything, ASID 0's, a page's of every ASID (va's page number), a page's last level */
.globl tlbiall
tlbiall:
	tlbi vmalle1
	ret

.globl tlbiasid0
tlbiasid0:
	tlbi aside1, xzr
	ret

.globl tlbiva
tlbiva:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	tlbi vaae1, x0
	ldp x29, x30, [sp], #16
	ret

.globl tlbivale
tlbivale:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	tlbi vale1, x0
	ldp x29, x30, [sp], #16
	ret

/* caches, by address: data cleaned and invalidated to coherence, cleaned to unification; instructions */
.globl dccivac
dccivac:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	dc civac, x0
	ldp x29, x30, [sp], #16
	ret

.globl dccvau
dccvau:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	dc cvau, x0
	ldp x29, x30, [sp], #16
	ret

.globl icivau
icivau:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	ic ivau, x0
	ldp x29, x30, [sp], #16
	ret

.globl icialluis
icialluis:
	ic ialluis
	ret

/*
 * fpuon: FP and SIMD untrapped at EL0 and EL1 (CPACR_EL1.FPEN, bits
 * 21:20, Arm ARM D19.2), first thing on every CPU: QBE's variadic
 * functions store q0-q7 whatever the call (design.md D18), so no C may run
 * before it (entry.S, head.S). Only x9 is changed: an entry's arguments
 * are in x0 on (apentry's limine_mp_info).
 */
.globl fpuon
fpuon:
	mrs x9, cpacr_el1
	orr x9, x9, #0x300000
	msr cpacr_el1, x9
	isb
	ret

/* a moment's rest in a loop that waits for another CPU */
.globl archpause
archpause:
	yield
	ret

/* rndr64(&v): RNDR (S3_3_C2_C4_0, FEAT_RNG); NZCV.Z clear says v is good: 1, else 0 */
.globl rndr64
rndr64:
	mrs x1, s3_3_c2_c4_0
	b.eq 1f
	str x1, [x0]
	mov w0, #1
	ret
1:
	mov w0, #0
	ret

/* interrupts (DAIF.I, bit 7): splhi returns whether they were on */
.globl splhi
splhi:
	mrs x1, daif
	msr daifset, #2
	ubfx x1, x1, #7, #1
	eor w0, w1, #1
	ret

.globl spllo
spllo:
	msr daifclr, #2
	ret

.globl splx
splx:
	cbz w0, 1f
	msr daifclr, #2
	ret
1:
	msr daifset, #2
	ret

/* wfi wakes for an interrupt pending though masked, which is taken as they're let in */
.globl archidle
archidle:
	msr daifset, #2
	wfi
	msr daifclr, #2
	ret

.globl archhalt
archhalt:
	msr daifset, #0xf
	wfi
	b archhalt

/* the self-tests' mistakes on purpose: a breakpoint, an undefined instruction */
.globl archbreak
archbreak:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	brk #0
	ldp x29, x30, [sp], #16
	ret

.globl archillegal
archillegal:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	udf #0
	ldp x29, x30, [sp], #16
	ret

/* semihost(op, block): an Arm semihosting call (w0, x1), which QEMU takes with -semihosting */
.globl semihost
semihost:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	hlt #0xf000
	ldp x29, x30, [sp], #16
	ret

/*
 * A PSCI call by its conduit (ARM DEN 0028, SMCCC 1.0): x0 the function,
 * x1-x3 its arguments, the result in x0; x4-x17 may be lost, as a call may
 * lose them anyway.
 */
.globl hvccall
hvccall:
	hvc #0
	ret

.globl smccall
smccall:
	smc #0
	ret
