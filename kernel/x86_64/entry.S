/*
 * entry.S: the ways into the kernel that can't be written in C.
 *
 * Every interrupt and exception vector has a 16-byte stub in trapstubs
 * (vector n's is at trapstubs + 16*n). A stub pushes a zero where the CPU
 * pushed no error code, then its vector number, and joins alltraps, which
 * completes the Ureg (dat.h) on the stack and calls trap(Ureg*).
 *
 * In the kernel GS's base is this CPU's Mach; in user mode it is the
 * user's, with the Mach's waiting in the MSR swapgs exchanges it with. So
 * a trap from user mode (the saved CS has privilege 3) swaps on the way in
 * and again on the way out.
 */

#define Ucs	(0x20|3)
#define Uds	(0x18|3)
#define Vsyscall 256
#define Machkstack 8		/* offsetof(Mach, kstack): arch.c checks */
#define Machusp	16

.text

.globl trapstubs
.balign 16
trapstubs:
vector = 0
.rept 256
	.balign 16
	/* the CPU pushes an error code itself for these exceptions */
	.if (vector == 8) || ((vector >= 10) && (vector <= 14)) || (vector == 17) || (vector == 21) || (vector == 29) || (vector == 30)
	.else
	pushq	$0
	.endif
	pushq	$vector
	jmp	alltraps
	vector = vector + 1
.endr

.balign 16
alltraps:
	testb	$3, 24(%rsp)		/* the CS the CPU pushed, above the vector and error code */
	jz	1f
	swapgs
1:
	pushq	%r15
	pushq	%r14
	pushq	%r13
	pushq	%r12
	pushq	%r11
	pushq	%r10
	pushq	%r9
	pushq	%r8
	pushq	%rbp
	pushq	%rdi
	pushq	%rsi
	pushq	%rdx
	pushq	%rcx
	pushq	%rbx
	pushq	%rax
	movq	%rsp, %rdi
	cld
	call	trap
.globl trapret
trapret:
	popq	%rax
	popq	%rbx
	popq	%rcx
	popq	%rdx
	popq	%rsi
	popq	%rdi
	popq	%rbp
	popq	%r8
	popq	%r9
	popq	%r10
	popq	%r11
	popq	%r12
	popq	%r13
	popq	%r14
	popq	%r15
	addq	$16, %rsp		/* the vector and the error code */
	testb	$3, 8(%rsp)		/* back to user mode? */
	jz	1f
	swapgs
1:
	iretq

/*
 * noreturn void touser(Ureg *u)
 * Leave for user mode with the registers in u, which is at the top of the
 * kernel stack (where a trap from user mode would have put it).
 */
.globl touser
touser:
	cli
	movq	%rdi, %rsp
	jmp	trapret

/*
 * The syscall instruction arrives here (LSTAR), with interrupts off
 * (SFMASK), the user's pc in rcx and flags in r11, and the user's stack.
 * Build a Ureg on the kernel stack as a trap from user mode would, so
 * that everything after (notes, fork, exec, touser) sees one kind of
 * frame, and leave the same way, by iretq.
 */
.globl syscallentry
syscallentry:
	swapgs
	movq	%rsp, %gs:Machusp
	movq	%gs:Machkstack, %rsp
	pushq	$Uds			/* ss */
	pushq	%gs:Machusp		/* sp */
	pushq	%r11			/* flags */
	pushq	$Ucs			/* cs */
	pushq	%rcx			/* pc */
	pushq	$0			/* error */
	pushq	$Vsyscall		/* type */
	pushq	%r15
	pushq	%r14
	pushq	%r13
	pushq	%r12
	pushq	%r11
	pushq	%r10
	pushq	%r9
	pushq	%r8
	pushq	%rbp
	pushq	%rdi
	pushq	%rsi
	pushq	%rdx
	pushq	%rcx
	pushq	%rbx
	pushq	%rax
	movq	%rsp, %rdi
	xorl	%ebp, %ebp		/* a backtrace stops here */
	cld
	call	syscall
	jmp	trapret

/*
 * void gdtload(void *gdtr, u64 cs, u64 ds)
 * Load the GDT and every segment register from it. CS can only be loaded
 * by a far transfer, so return through one.
 */
.globl gdtload
gdtload:
	lgdt	(%rdi)
	movw	%dx, %ds
	movw	%dx, %es
	movw	%dx, %ss
	xorl	%eax, %eax
	movw	%ax, %fs
	movw	%ax, %gs
	popq	%rax			/* our return address */
	pushq	%rsi
	pushq	%rax
	lretq

/*
 * noreturn void archstack(void *top, void (*fn)(void))
 * Call fn on a new stack. The zero frame pointer and return address are
 * where a backtrace stops.
 */
.globl archstack
archstack:
	movq	%rdi, %rsp
	xorl	%ebp, %ebp
	pushq	$0
	jmp	*%rsi

/*
 * Labels (port.h): setjmp and longjmp. A Label is sp, pc, then the
 * registers the System V ABI says a call preserves: rbx rbp r12 r13 r14 r15.
 */
.globl setlabel
setlabel:
	movq	(%rsp), %rax		/* where the call returns to */
	leaq	8(%rsp), %rcx		/* and the stack as it will be then */
	movq	%rcx, 0(%rdi)
	movq	%rax, 8(%rdi)
	movq	%rbx, 16(%rdi)
	movq	%rbp, 24(%rdi)
	movq	%r12, 32(%rdi)
	movq	%r13, 40(%rdi)
	movq	%r14, 48(%rdi)
	movq	%r15, 56(%rdi)
	xorl	%eax, %eax
	ret

.globl gotolabel
gotolabel:
	movq	16(%rdi), %rbx
	movq	24(%rdi), %rbp
	movq	32(%rdi), %r12
	movq	40(%rdi), %r13
	movq	48(%rdi), %r14
	movq	56(%rdi), %r15
	movq	0(%rdi), %rsp
	movl	$1, %eax
	jmpq	*8(%rdi)

/* Mach *machp(void): GS's base is this CPU's Mach, whose first word points at itself */
.globl machp
machp:
	movq	%gs:0, %rax
	ret
