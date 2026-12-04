/*
 * dat.h: AArch64's data structures.
 */

/*
 * Ureg: the registers as saved on the kernel stack by every exception
 * (entry.S, which must store them in this order). 36 words, so the stack
 * stays 16-byte aligned below it.
 */
struct Ureg {
	u64	r[31];		/* x0 to x30; x29 the frame pointer, x30 the link register */
	u64	sp;		/* the stack pointer of where it came from */
	u64	pc;		/* ELR_EL1 */
	u64	psr;		/* SPSR_EL1 */
	u64	type;		/* Tsync...: which of the vectors it came by */
	u64	esr;		/* ESR_EL1, for a synchronous exception: why */
};

enum {
	/* Ureg.type: the vector's kind (ARM ARM D1.10.2, "Exception vectors") */
	Tsync	= 0,
	Tirq	= 1,
	Tfiq	= 2,
	Terror	= 3,

	/* SPSR and PSTATE bits (ARM ARM C5.2.18) */
	Psrmode	= 0xf,		/* M[3:0]: 0 is EL0, 5 EL1 with its own stack pointer */
	Psrel0	= 0x0,
	Psrel1h	= 0x5,
	PsrF	= 1<<6,		/* DAIF: FIQ, IRQ, SError, debug masked */
	PsrI	= 1<<7,
	PsrA	= 1<<8,
	PsrD	= 1<<9,
	Psrnzcv	= 0xfULL<<28,	/* the condition flags: all a note handler may change */

	/* ESR_EL1's exception class, bits 31:26 (ARM ARM D17.2.37) */
	Ecunknown = 0x00,
	Ecsvc	= 0x15,		/* svc in AArch64 */
	Ecsys	= 0x18,		/* a system register's access trapped */
	Eciabtlow = 0x20,	/* instruction abort from EL0 */
	Eciabt	= 0x21,		/* from EL1 */
	Ecpcalign = 0x22,
	Ecdabtlow = 0x24,	/* data abort from EL0 */
	Ecdabt	= 0x25,		/* from EL1 */
	Ecspalign = 0x26,
	Ecfp	= 0x2c,		/* a floating point exception */
	Ecserror = 0x2f,
	Ecbrk	= 0x3c,		/* brk */
};
