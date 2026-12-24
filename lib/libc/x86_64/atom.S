/*
 * atom.S: ainc, adec and cas for x86-64 (libc.h), as Plan 9's are, in
 * assembly: C has them only as a compiler's builtins, and cproc (D18) has
 * none. A locked read-modify-write is a full barrier on x86-64 (Intel's
 * SDM, volume 3, 9.2.2), more than the acquire and release Lock needs.
 */

.text

/* ainc(p): *p+1, atomically; the value after */
.globl ainc
ainc:
	movl	$1, %eax
	lock
	xaddq	%rax, (%rdi)
	incq	%rax
	ret

/* adec(p): *p-1, atomically; the value after */
.globl adec
adec:
	movq	$-1, %rax
	lock
	xaddq	%rax, (%rdi)
	decq	%rax
	ret

/* cas(p, old, new): if *p is old, make it new; 1 if it was */
.globl cas
cas:
	movq	%rsi, %rax
	xorl	%ecx, %ecx
	lock
	cmpxchgq	%rdx, (%rdi)
	sete	%cl
	movl	%ecx, %eax
	ret
