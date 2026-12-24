/*
 * head.S: the kernel as a Linux arm64 Image (docs/platforms.md, "The Linux
 * arm64 boot protocol"; the protocol is Linux's
 * Documentation/arch/arm64/booting.rst). The Image is the kernel's file
 * made flat (llvm-objcopy -O binary), so it begins with this header, at
 * the start of the text; Limine, which loads the ELF file, never runs it.
 *
 * A boot loader puts the Image at a 2 MB boundary (text_offset is 0), and
 * jumps to its first byte at EL2 or EL1 with the MMU and data cache off,
 * interrupts masked, and the device tree's physical address in x0. Here:
 * down to EL1, page tables just enough for the kernel to run at its link
 * address (the image there, in 2 MB blocks; the image's identity map, for
 * the instruction that turns the MMU on; the device tree in the direct
 * map), the MMU on, and on to boot-linux.c, which maps the rest of memory.
 * CPUs that PSCI's CPU_ON starts come in at linuxapentry the same way.
 *
 * With the MMU off every data access is to Device memory, which takes
 * aligned accesses only, and the data cache may hold lines of what's
 * written here from before: the tables are invalidated in it when made.
 */

#define KZERO		0xffff000000000000
#define Block		0x0000000000000701	/* a 2 MB block: valid, AF, inner shareable, normal memory (MAIR index 0) */
#define Blockxn		0x0060000000000701	/* the same, executable by nobody (PXN, UXN) */
#define Table		3
#define Mair		0x4400ff		/* mmu.c's: normal, Device-nGnRnE, normal non-cacheable */
#define Tcr		0xb5103510		/* mmu.c's, but for the physical address size */
#define Sctlr		0x30d0199d		/* MMU, caches, stack alignment checked, and the RES1 bits */
#define Sctlroff	0x30d00800		/* the RES1 bits: what EL1 is given at EL2 */

.section .text.head, "ax"
.globl imagehead
imagehead:
	b	linuxentry		/* code0 */
	.long	0			/* code1 */
	.quad	0			/* text_offset */
	.quad	imagesize		/* image_size, BSS included: kernel.ld */
	.quad	0xa			/* flags: little-endian, 4 KB pages, anywhere in memory */
	.quad	0, 0, 0
	.ascii	"ARM\x64"		/* magic */
	.long	0

.text
linuxentry:
	mov	x21, x0			/* the device tree's physical address */
	adrp	x22, imagehead		/* and the image's: the MMU is off, so this is physical */
	bl	toel1
	bl	tables
	bl	mmuon
	ldr	x9, =linuxhigh
	br	x9
linuxhigh:
	ldr	x9, =bootstack + 16384
	mov	sp, x9
	bl	fpuon			/* before any C: cpu.S */
	mov	x29, #0
	mov	x30, #0
	mov	x0, x21
	mov	x1, x22
	b	linuxstart

/* a CPU that PSCI started: the tables are made */
.globl linuxapentry
linuxapentry:
	bl	toel1
	bl	mmuon
	ldr	x9, =linuxaphigh
	br	x9
linuxaphigh:
	ldr	x9, =apstack + 16384
	mov	sp, x9
	bl	fpuon
	mov	x29, #0
	mov	x30, #0
	b	linuxapstart

/*
 * From EL2, if that's where it is, to EL1h, returning there: EL1 runs
 * AArch64, reads the counter and its own timer, reaches the GIC's
 * registers and FP untrapped. At EL1 already, just onto SP_EL1.
 */
toel1:
	mrs	x9, CurrentEL
	cmp	x9, #(2<<2)
	b.eq	1f
	msr	spsel, #1
	ret
1:
	mov	x9, #(1<<31)		/* HCR_EL2.RW: EL1 is AArch64 */
	msr	hcr_el2, x9
	isb
	mrs	x9, pmcr_el0		/* MDCR_EL2: debug exceptions EL1's, its PMU counters all EL1's (HPMN) */
	ubfx	x9, x9, #11, #5
	msr	mdcr_el2, x9
	mrs	x9, cnthctl_el2
	orr	x9, x9, #3		/* EL1PCTEN, EL1PCEN */
	msr	cnthctl_el2, x9
	msr	cntvoff_el2, xzr
	mrs	x9, midr_el1
	msr	vpidr_el2, x9
	mrs	x9, mpidr_el1
	msr	vmpidr_el2, x9
	mov	x9, #0x33ff		/* CPTR_EL2: nothing trapped */
	msr	cptr_el2, x9
	msr	hstr_el2, xzr
	mrs	x9, id_aa64pfr0_el1	/* a GICv3's system registers: EL1 may use them */
	ubfx	x9, x9, #24, #4
	cbz	x9, 2f
	mrs	x9, icc_sre_el2
	orr	x9, x9, #1		/* SRE */
	orr	x9, x9, #8		/* Enable: EL1 may */
	msr	icc_sre_el2, x9
	isb
2:
	ldr	x9, =Sctlroff
	msr	sctlr_el1, x9
	mov	x9, #0x3c5		/* EL1h, DAIF masked */
	msr	spsr_el2, x9
	msr	elr_el2, x30
	eret

/*
 * The tables, in the image's BSS (bootl0hi... below), which the Image's
 * file holds as zeros: x22 the image's physical address, x21 the device
 * tree's. With the MMU off, adrp gives a physical address.
 */
tables:
	ldr	x10, =imagesize
	add	x10, x10, #0x200000
	sub	x10, x10, #1
	lsr	x10, x10, #21		/* the image's 2 MB blocks */

	/* TTBR1: the image at 0xffffffff80000000 (level 0 entry 511, level 1 510, level 2 from 0) */
	adrp	x0, bootl0hi
	adrp	x1, bootl1img
	orr	x2, x1, #Table
	str	x2, [x0, #511*8]
	adrp	x2, bootl2img
	orr	x3, x2, #Table
	str	x3, [x1, #510*8]
	ldr	x4, =Block
	orr	x4, x4, x22
	mov	x5, x10
3:
	str	x4, [x2], #8
	add	x4, x4, #0x200000
	subs	x5, x5, #1
	b.ne	3b

	/* TTBR0: the image where it is, for the moment the MMU comes on: in one gigabyte, or it stops here */
	add	x9, x22, x10, lsl #21
	sub	x9, x9, #1
	eor	x9, x9, x22
	lsr	x9, x9, #30
	cbz	x9, 7f
8:
	wfe				/* there's no console to say so */
	b	8b
7:
	adrp	x0, bootl0lo
	adrp	x1, bootl1lo
	orr	x2, x1, #Table
	lsr	x3, x22, #39
	str	x2, [x0, x3, lsl #3]
	adrp	x2, bootl2lo
	orr	x3, x2, #Table
	ubfx	x4, x22, #30, #9
	str	x3, [x1, x4, lsl #3]
	ubfx	x4, x22, #21, #9
	add	x2, x2, x4, lsl #3
	ldr	x4, =Block
	orr	x4, x4, x22
	mov	x5, x10
4:
	str	x4, [x2], #8
	add	x4, x4, #0x200000
	subs	x5, x5, #1
	b.ne	4b

	/* the device tree in the direct map: KZERO's level 0 entry, then the blocks it's in, up to two */
	adrp	x0, bootl0hi
	adrp	x1, bootl1dm
	orr	x2, x1, #Table
	ubfx	x3, x21, #39, #9
	str	x2, [x0, x3, lsl #3]
	adrp	x2, bootl2dm
	orr	x3, x2, #Table
	ubfx	x4, x21, #30, #9
	str	x3, [x1, x4, lsl #3]
	ldr	w9, [x21, #4]		/* its totalsize, big-endian */
	rev	w9, w9
	add	x9, x21, x9
	sub	x9, x9, #1		/* its last byte */
	ldr	x4, =Blockxn
	and	x5, x21, #~0x1fffff
	orr	x4, x4, x5
	ubfx	x6, x21, #21, #9
	str	x4, [x2, x6, lsl #3]
	lsr	x7, x9, #21
	cmp	x7, x5, lsr #21
	b.eq	5f
	cmp	x6, #511		/* the next block's in the next gigabyte: not mapped, the tree is cut short */
	b.eq	5f
	add	x4, x4, #0x200000
	add	x6, x6, #1
	str	x4, [x2, x6, lsl #3]
5:
	/* what the data cache may have of the tables from before: gone */
	mrs	x9, ctr_el0
	ubfx	x9, x9, #16, #4
	mov	x10, #4
	lsl	x10, x10, x9		/* the smallest line */
	adrp	x0, bootl0hi
	adrp	x1, boottablesend
6:
	dc	ivac, x0
	add	x0, x0, x10
	cmp	x0, x1
	b.lo	6b
	dsb	sy
	ret

/* the MMU on, with the tables tables made; returns to the caller's physical address, still mapped */
mmuon:
	tlbi	vmalle1
	dsb	nsh
	ldr	x9, =Mair
	msr	mair_el1, x9
	ldr	x9, =Tcr
	mrs	x10, id_aa64mmfr0_el1
	and	x10, x10, #0xf
	cmp	x10, #5
	mov	x11, #5
	csel	x10, x10, x11, ls
	bfi	x9, x10, #32, #3	/* IPS: the physical address size, at most 48 bits */
	msr	tcr_el1, x9
	adrp	x9, bootl0lo
	msr	ttbr0_el1, x9
	adrp	x9, bootl0hi
	msr	ttbr1_el1, x9
	isb
	ldr	x9, =Sctlr
	msr	sctlr_el1, x9
	isb
	ic	iallu
	dsb	nsh
	isb
	ret

.ltorg

/*
 * The boot tables (boot-linux.c adds the rest of the direct map to them),
 * and the stacks the first CPU, and each other as it's started, runs on
 * until there are the kernel's own.
 */
.bss
.balign 4096
.globl bootl0hi, bootl1dm
bootl0hi:	.space 4096
bootl1img:	.space 4096
bootl2img:	.space 4096
bootl0lo:	.space 4096
bootl1lo:	.space 4096
bootl2lo:	.space 4096
bootl1dm:	.space 4096
bootl2dm:	.space 4096
boottablesend:
.balign 16
bootstack:	.space 16384
apstack:	.space 16384
