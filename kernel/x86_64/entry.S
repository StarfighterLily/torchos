/*
 * entry.S: the ways into the kernel that can't be written in C.
 *
 * Every interrupt and exception vector has a 16-byte stub in trapstubs
 * (vector n's is at trapstubs + 16*n). A stub pushes a zero where the CPU
 * pushed no error code, then its vector number, and joins alltraps, which
 * completes the Ureg (dat.h) on the stack and calls trap(Ureg*).
 */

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
	iretq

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
