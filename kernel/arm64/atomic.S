/*
 * atomic.S: the functions libatomic names for GCC's __atomic builtins,
 * which cproc makes calls of (design.md D18: QBE has no atomic
 * instruction); clang's kernel does them inline and calls none of these.
 * Only the ones the kernel uses (on either machine) are here: another is
 * an undefined symbol when the cproc kernel is linked, not a fault. Every
 * one is sequentially consistent whatever order it is asked for, as
 * clang makes a seq_cst one for ARMv8.0 (no LSE): ldar and stlr, and a
 * read-modify-write a load-acquire exclusive, store-release exclusive
 * loop (Arm ARM B2.3, "Load-Acquire, Store-Release"). Arguments in x0-x7,
 * as cpu.S's; w for 4 bytes, x for 8.
 */

.text

/* T __atomic_load_N(T *p, int order) */
.globl __atomic_load_1
__atomic_load_1:
	ldarb w0, [x0]
	ret

.globl __atomic_load_4
__atomic_load_4:
	ldar w0, [x0]
	ret

.globl __atomic_load_8
__atomic_load_8:
	ldar x0, [x0]
	ret

/* void __atomic_store_N(T *p, T v, int order) */
.globl __atomic_store_4
__atomic_store_4:
	stlr w1, [x0]
	ret

.globl __atomic_store_8
__atomic_store_8:
	stlr x1, [x0]
	ret

/* T __atomic_exchange_N(T *p, T v, int order): what *p was */
.globl __atomic_exchange_4
__atomic_exchange_4:
1:
	ldaxr w2, [x0]
	stlxr w3, w1, [x0]
	cbnz w3, 1b
	mov w0, w2
	ret

/*
 * bool __atomic_compare_exchange_N(T *p, T *expected, T desired, int
 * success, int failure): *p = desired if *p was *expected, else *expected
 * = *p; whether it was. (GCC's weak argument isn't passed: cproc drops it.)
 * clrex lets go of the exclusive monitor a failure took.
 */
.globl __atomic_compare_exchange_4
__atomic_compare_exchange_4:
	ldr w3, [x1]
1:
	ldaxr w4, [x0]
	cmp w4, w3
	b.ne 2f
	stlxr w5, w2, [x0]
	cbnz w5, 1b
	mov w0, #1
	ret
2:
	clrex
	str w4, [x1]
	mov w0, #0
	ret

.globl __atomic_compare_exchange_8
__atomic_compare_exchange_8:
	ldr x3, [x1]
1:
	ldaxr x4, [x0]
	cmp x4, x3
	b.ne 2f
	stlxr w5, x2, [x0]
	cbnz w5, 1b
	mov w0, #1
	ret
2:
	clrex
	str x4, [x1]
	mov w0, #0
	ret

/* T __atomic_fetch_OP_N(T *p, T v, int order): what *p was; __atomic_OP_fetch_N: what it is now */
.globl __atomic_fetch_add_4
__atomic_fetch_add_4:
1:
	ldaxr w2, [x0]
	add w3, w2, w1
	stlxr w4, w3, [x0]
	cbnz w4, 1b
	mov w0, w2
	ret

.globl __atomic_add_fetch_4
__atomic_add_fetch_4:
1:
	ldaxr w2, [x0]
	add w2, w2, w1
	stlxr w3, w2, [x0]
	cbnz w3, 1b
	mov w0, w2
	ret

.globl __atomic_add_fetch_8
__atomic_add_fetch_8:
1:
	ldaxr x2, [x0]
	add x2, x2, x1
	stlxr w3, x2, [x0]
	cbnz w3, 1b
	mov x0, x2
	ret

.globl __atomic_sub_fetch_4
__atomic_sub_fetch_4:
1:
	ldaxr w2, [x0]
	sub w2, w2, w1
	stlxr w3, w2, [x0]
	cbnz w3, 1b
	mov w0, w2
	ret

.globl __atomic_sub_fetch_8
__atomic_sub_fetch_8:
1:
	ldaxr x2, [x0]
	sub x2, x2, x1
	stlxr w3, x2, [x0]
	cbnz w3, 1b
	mov x0, x2
	ret

.globl __atomic_fetch_and_8
__atomic_fetch_and_8:
1:
	ldaxr x2, [x0]
	and x3, x2, x1
	stlxr w4, x3, [x0]
	cbnz w4, 1b
	mov x0, x2
	ret

.globl __atomic_fetch_or_8
__atomic_fetch_or_8:
1:
	ldaxr x2, [x0]
	orr x3, x2, x1
	stlxr w4, x3, [x0]
	cbnz w4, 1b
	mov x0, x2
	ret

/* void __atomic_thread_fence(int order) */
.globl __atomic_thread_fence
__atomic_thread_fence:
	dmb ish
	ret
