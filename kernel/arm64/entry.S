/*
 * entry.S: the ways into the kernel that can't be written in C.
 *
 * The exception vectors (ARM ARM D1.10.2): sixteen entries of 128 bytes,
 * four kinds (synchronous, IRQ, FIQ, SError) from each of four places. The
 * kernel runs at EL1 on SP_EL1, so a trap from the kernel arrives by the
 * second group, on the stack it interrupted; one from user mode by the
 * third, on SP_EL1 as user mode left it, which is the top of the
 * process's kernel stack (the Ureg there is where uret came from). AArch32
 * isn't run, and the first group (SP_EL0 at EL1) is never used: both are
 * mistakes, and panic.
 *
 * Each entry makes room for a Ureg (dat.h), saves x0 and x1, and goes to
 * a common part with the kind in x0; that saves the rest and calls
 * trap(Ureg*). Returning goes back by trapret, which is also how a new
 * process first reaches user mode (gouser).
 */

#define Uregsize	288
#define Usp		248		/* offsetof(Ureg, sp) */
#define Upc		256
#define Upsr		264
#define Utype		272
#define Uesr		280
#define Tsync		0
#define Tirq		1
#define Tfiq		2
#define Terror		3
#define Tbad		0x100		/* a vector that should never be taken */
#define Tovf		0x200		/* the kernel's stack ran into its guard page */
#define Stackroom	(Uregsize+16)	/* what fromel1 pushes */

.macro VECTOR kind, from
	.balign 128
	sub	sp, sp, #Uregsize
	stp	x0, x1, [sp, #0]
	mov	x0, #\kind
	b	\from
.endm

.text
.balign 2048
.globl vectors
vectors:
	VECTOR Tbad|Tsync, fromel1	/* current EL, SP_EL0 */
	VECTOR Tbad|Tirq, fromel1
	VECTOR Tbad|Tfiq, fromel1
	VECTOR Tbad|Terror, fromel1
	.balign 128			/* current EL, SP_EL1: the kernel */
	b	el1sync
	VECTOR Tirq, fromel1
	VECTOR Tfiq, fromel1
	VECTOR Terror, fromel1
	VECTOR Tsync, fromel0		/* lower EL, AArch64: user mode */
	VECTOR Tirq, fromel0
	VECTOR Tfiq, fromel0
	VECTOR Terror, fromel0
	VECTOR Tbad|Tsync, fromel0	/* lower EL, AArch32 */
	VECTOR Tbad|Tirq, fromel0
	VECTOR Tbad|Tfiq, fromel0
	VECTOR Tbad|Terror, fromel0

.macro SAVE
	stp	x2, x3, [sp, #16]
	stp	x4, x5, [sp, #32]
	stp	x6, x7, [sp, #48]
	stp	x8, x9, [sp, #64]
	stp	x10, x11, [sp, #80]
	stp	x12, x13, [sp, #96]
	stp	x14, x15, [sp, #112]
	stp	x16, x17, [sp, #128]
	stp	x18, x19, [sp, #144]
	stp	x20, x21, [sp, #160]
	stp	x22, x23, [sp, #176]
	stp	x24, x25, [sp, #192]
	stp	x26, x27, [sp, #208]
	stp	x28, x29, [sp, #224]
	str	x30, [sp, #240]
	str	x0, [sp, #Utype]
	mrs	x0, elr_el1
	mrs	x1, spsr_el1
	stp	x0, x1, [sp, #Upc]
	mrs	x0, esr_el1
	str	x0, [sp, #Uesr]
.endm

/*
 * A synchronous exception in the kernel may be its stack running into the
 * guard page below it, and pushing the Ureg there would fault again, for
 * ever. So first the room below the stack pointer is asked of the MMU
 * (AT S1E1W, ARM ARM C5.5.2): if it can't be written, the exception goes
 * on a stack of its own, marked Tovf, and trap panics. TPIDRRO_EL0 holds
 * x0 meanwhile, and is cleared after: user mode can read it.
 */
el1sync:
	msr	tpidrro_el0, x0
	sub	x0, sp, #Stackroom
	at	s1e1w, x0
	isb
	mrs	x0, par_el1
	tbnz	x0, #0, 1f
	mrs	x0, tpidrro_el0
	msr	tpidrro_el0, xzr
	sub	sp, sp, #Uregsize
	stp	x0, x1, [sp, #0]
	mov	x0, #Tsync
	b	fromel1
1:
	adrp	x0, ovfstack + 16384
	add	x0, x0, :lo12:ovfstack + 16384
	mov	sp, x0
	mrs	x0, tpidrro_el0
	msr	tpidrro_el0, xzr
	sub	sp, sp, #Uregsize
	stp	x0, x1, [sp, #0]
	mov	x0, #(Tsync|Tovf)
	b	fromel1

fromel1:
	SAVE
	add	x0, sp, #Uregsize	/* the stack as it was */
	str	x0, [sp, #Usp]
	ldr	x0, [sp, #Upc]		/* a frame record, so a backtrace goes on into what was interrupted */
	stp	x29, x0, [sp, #-16]!
	mov	x29, sp
	add	x0, sp, #16
	bl	trap
	add	sp, sp, #16
	b	trapret

fromel0:
	SAVE
	mrs	x0, sp_el0
	str	x0, [sp, #Usp]
	mov	x29, #0			/* a backtrace stops here */
	mov	x0, sp
	bl	trap
	/* fall through */

.globl trapret
trapret:
	msr	daifset, #2		/* uret returns with them off; the kernel's own trap may not */
	ldp	x0, x1, [sp, #Upc]
	msr	elr_el1, x0
	msr	spsr_el1, x1
	tst	x1, #0xf		/* back to EL0? then its stack pointer too */
	b.ne	1f
	ldr	x0, [sp, #Usp]
	msr	sp_el0, x0
1:
	ldp	x0, x1, [sp, #0]
	ldp	x2, x3, [sp, #16]
	ldp	x4, x5, [sp, #32]
	ldp	x6, x7, [sp, #48]
	ldp	x8, x9, [sp, #64]
	ldp	x10, x11, [sp, #80]
	ldp	x12, x13, [sp, #96]
	ldp	x14, x15, [sp, #112]
	ldp	x16, x17, [sp, #128]
	ldp	x18, x19, [sp, #144]
	ldp	x20, x21, [sp, #160]
	ldp	x22, x23, [sp, #176]
	ldp	x24, x25, [sp, #192]
	ldp	x26, x27, [sp, #208]
	ldp	x28, x29, [sp, #224]
	ldr	x30, [sp, #240]
	add	sp, sp, #Uregsize
	eret
	dsb	nsh			/* nothing past an eret is run, but a CPU may look: Spectre's lesson */
	isb

/*
 * noreturn void gouser(Ureg *u)
 * Leave for user mode with the registers in u, which is at the top of the
 * kernel stack, so SP_EL1 is that top once they're off it.
 */
.globl gouser
gouser:
	msr	daifset, #2
	mov	sp, x0
	b	trapret

/*
 * Where Limine enters, on each CPU: at EL1 but on SP_EL0 (EL1t), with
 * SP_EL1 whatever firmware left. The kernel runs on SP_EL1 (EL1h), so a
 * trap is taken on the stack it interrupts: the loader's stack becomes
 * SP_EL1's. _start is the first CPU's (boot-limine.c's limstart follows),
 * apentry the others' (its goto_address; x0 is the CPU's information).
 */
.globl _start
_start:
	mov	x9, sp
	msr	spsel, #1
	mov	sp, x9
	bl	fpuon			/* before any C: cpu.S */
	mov	x29, #0
	mov	x30, #0
	b	limstart

.globl apentry
apentry:
	mov	x9, sp
	msr	spsel, #1
	mov	sp, x9
	bl	fpuon
	mov	x29, #0
	mov	x30, #0
	b	limapstart

/*
 * noreturn void archstack(void *top, void (*fn)(void))
 * Call fn on a new stack, with no frame for a backtrace to go past.
 */
.globl archstack
archstack:
	mov	sp, x0
	mov	x29, #0
	mov	x30, #0
	mov	x19, x1
	bl	loaderdone		/* off the loader's stack: its identity map can go (mmu.c) */
	mov	x30, #0
	br	x19

/*
 * Labels (port.h): sp, pc, then what AAPCS64 says a call keeps, x19 to
 * x29 (the kernel has no FP registers to keep).
 */
.globl setlabel
setlabel:
	mov	x1, sp
	stp	x1, x30, [x0, #0]
	stp	x19, x20, [x0, #16]
	stp	x21, x22, [x0, #32]
	stp	x23, x24, [x0, #48]
	stp	x25, x26, [x0, #64]
	stp	x27, x28, [x0, #80]
	str	x29, [x0, #96]
	mov	x0, #0
	ret

.globl gotolabel
gotolabel:
	ldp	x1, x30, [x0, #0]
	mov	sp, x1
	ldp	x19, x20, [x0, #16]
	ldp	x21, x22, [x0, #32]
	ldp	x23, x24, [x0, #48]
	ldp	x25, x26, [x0, #64]
	ldp	x27, x28, [x0, #80]
	ldr	x29, [x0, #96]
	mov	x0, #1
	ret

/* Mach *machp(void): TPIDR_EL1 holds this CPU's */
.globl machp
machp:
	mrs	x0, tpidr_el1
	ret

/*
 * The user's FP and SIMD registers (port.h's Fpsize): v0 to v31, then FPCR
 * and FPSR, 520 bytes at a 16-byte aligned address; then TPIDR_EL0.
 */
.globl fpusave
fpusave:
	stp	q0, q1, [x0, #0]
	stp	q2, q3, [x0, #32]
	stp	q4, q5, [x0, #64]
	stp	q6, q7, [x0, #96]
	stp	q8, q9, [x0, #128]
	stp	q10, q11, [x0, #160]
	stp	q12, q13, [x0, #192]
	stp	q14, q15, [x0, #224]
	stp	q16, q17, [x0, #256]
	stp	q18, q19, [x0, #288]
	stp	q20, q21, [x0, #320]
	stp	q22, q23, [x0, #352]
	stp	q24, q25, [x0, #384]
	stp	q26, q27, [x0, #416]
	stp	q28, q29, [x0, #448]
	stp	q30, q31, [x0, #480]
	mrs	x1, fpcr
	mrs	x2, fpsr
	str	w1, [x0, #512]
	str	w2, [x0, #516]
	mrs	x1, tpidr_el0		/* the user's thread register, which no other process may see: in the spare words */
	str	x1, [x0, #520]
	ret

.globl fpurestore
fpurestore:
	ldp	q0, q1, [x0, #0]
	ldp	q2, q3, [x0, #32]
	ldp	q4, q5, [x0, #64]
	ldp	q6, q7, [x0, #96]
	ldp	q8, q9, [x0, #128]
	ldp	q10, q11, [x0, #160]
	ldp	q12, q13, [x0, #192]
	ldp	q14, q15, [x0, #224]
	ldp	q16, q17, [x0, #256]
	ldp	q18, q19, [x0, #288]
	ldp	q20, q21, [x0, #320]
	ldp	q22, q23, [x0, #352]
	ldp	q24, q25, [x0, #384]
	ldp	q26, q27, [x0, #416]
	ldp	q28, q29, [x0, #448]
	ldp	q30, q31, [x0, #480]
	ldr	w1, [x0, #512]
	ldr	w2, [x0, #516]
	msr	fpcr, x1
	msr	fpsr, x2
	ldr	x1, [x0, #520]
	msr	tpidr_el0, x1
	ret

/*
 * void ttbrswitch(u64 mair, u64 tcr, u64 ttbr1, u64 sctlr)
 * The kernel's own tables in place of the loader's (mmu.c), with the
 * memory types, translation controls and system controls they're written
 * for. The two map the kernel's text differently (the Linux path's in
 * 2 MB blocks, mmu.c's in pages), and having both in the TLB at once may
 * be a TLB conflict abort: so break before make (ARM ARM D8.14). It's
 * called at its identity address, which the loader's TTBR0 maps; walks of
 * TTBR1 are turned off (TCR_EL1.EPD1) and everything forgotten, then the
 * new tables put in; nothing here touches the stack. It returns to the
 * caller's address, in the new tables too.
 */
.globl ttbrswitch
ttbrswitch:
	dsb	ish			/* the tables written, before the walker may read them */
	mrs	x9, tcr_el1
	orr	x9, x9, #(1<<23)	/* EPD1 */
	msr	tcr_el1, x9
	isb
	tlbi	vmalle1
	dsb	nsh
	isb
	msr	mair_el1, x0
	msr	ttbr1_el1, x2
	msr	tcr_el1, x1
	msr	sctlr_el1, x3
	isb
	tlbi	vmalle1
	dsb	nsh
	isb
	ret

/* el1sync's stack for a kernel stack that has overflowed: there's a panic on it, so one is enough */
.bss
.balign 16
ovfstack:	.space 16384
