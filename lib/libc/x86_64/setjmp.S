/*
 * setjmp.S: setjmp and longjmp for x86-64. A jmp_buf keeps what the
 * System V convention says a call preserves (rbx, rbp, r12-r15), the
 * stack pointer as it will be after setjmp returns, and where it
 * returns to. The FP control words are left alone: nothing changes them.
 */

.text
.globl setjmp
setjmp:
	movq	%rbx, 0(%rdi)
	movq	%rbp, 8(%rdi)
	movq	%r12, 16(%rdi)
	movq	%r13, 24(%rdi)
	movq	%r14, 32(%rdi)
	movq	%r15, 40(%rdi)
	leaq	8(%rsp), %rdx		/* the caller's stack pointer, past the return address */
	movq	%rdx, 48(%rdi)
	movq	(%rsp), %rdx		/* the return address */
	movq	%rdx, 56(%rdi)
	xorl	%eax, %eax
	ret

/* longjmp(jmp_buf, v): setjmp returns again, with v (1 if v is 0) */
.globl longjmp
longjmp:
	movl	%esi, %eax
	testl	%eax, %eax
	jnz	1f
	incl	%eax
1:
	movq	0(%rdi), %rbx
	movq	8(%rdi), %rbp
	movq	16(%rdi), %r12
	movq	24(%rdi), %r13
	movq	32(%rdi), %r14
	movq	40(%rdi), %r15
	movq	48(%rdi), %rsp
	jmpq	*56(%rdi)
