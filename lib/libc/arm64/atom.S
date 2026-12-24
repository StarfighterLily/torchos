/*
 * atom.S: ainc, adec and cas for AArch64 (libc.h), as Plan 9's are, in
 * assembly: C has them only as a compiler's builtins, and cproc (D18) has
 * none. Each is a load-acquire exclusive and a store-release exclusive,
 * tried again until the store succeeds (the Arm ARM, B2.9), as clang makes
 * of __atomic_*_fetch with acquire and release for ARMv8.0, which has no
 * single instruction for them.
 */

.text

/* ainc(p): *p+1, atomically; the value after */
.globl ainc
ainc:
1:	ldaxr	x8, [x0]
	add	x8, x8, #1
	stlxr	w9, x8, [x0]
	cbnz	w9, 1b
	mov	x0, x8
	ret

/* adec(p): *p-1, atomically; the value after */
.globl adec
adec:
1:	ldaxr	x8, [x0]
	sub	x8, x8, #1
	stlxr	w9, x8, [x0]
	cbnz	w9, 1b
	mov	x0, x8
	ret

/* cas(p, old, new): if *p is old, make it new; 1 if it was */
.globl cas
cas:
1:	ldaxr	x8, [x0]
	cmp	x8, x1
	b.ne	2f
	stlxr	w8, x2, [x0]
	cbnz	w8, 1b
	mov	w0, #1
	ret
2:	mov	w0, wzr
	clrex
	ret
