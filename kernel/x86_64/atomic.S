/*
 * atomic.S: the functions libatomic names for GCC's __atomic builtins,
 * which cproc makes calls of (design.md D18: QBE has no atomic
 * instruction); clang's kernel does them inline and calls none of these.
 * Only the ones the kernel uses are here: another is an undefined symbol
 * when the cproc kernel is linked, not a fault. Every one is sequentially
 * consistent whatever order it is asked for, the strongest of them, as a
 * lock'd instruction on x86-64 is anyway: a load is a mov (every store
 * being an xchg or lock'd), a store an xchg, a read-modify-write lock'd
 * (Intel SDM vol. 3A, 9.2.3). Arguments in rdi, rsi, rdx..., as cpu.S's.
 */

.text

/* T __atomic_load_N(T *p, int order) */
.globl __atomic_load_1
__atomic_load_1:
	movzbl (%rdi), %eax
	ret

.globl __atomic_load_4
__atomic_load_4:
	movl (%rdi), %eax
	ret

.globl __atomic_load_8
__atomic_load_8:
	movq (%rdi), %rax
	ret

/* void __atomic_store_N(T *p, T v, int order) */
.globl __atomic_store_4
__atomic_store_4:
	xchgl %esi, (%rdi)
	ret

.globl __atomic_store_8
__atomic_store_8:
	xchgq %rsi, (%rdi)
	ret

/* T __atomic_exchange_N(T *p, T v, int order): what *p was */
.globl __atomic_exchange_4
__atomic_exchange_4:
	movl %esi, %eax
	xchgl %eax, (%rdi)
	ret

/*
 * bool __atomic_compare_exchange_N(T *p, T *expected, T desired, int
 * success, int failure): *p = desired if *p was *expected, else *expected
 * = *p; whether it was. (GCC's weak argument isn't passed: cproc drops it.)
 */
.globl __atomic_compare_exchange_4
__atomic_compare_exchange_4:
	movl (%rsi), %eax
	lock
	cmpxchgl %edx, (%rdi)
	je 1f
	movl %eax, (%rsi)
1:
	sete %al
	movzbl %al, %eax
	ret

.globl __atomic_compare_exchange_8
__atomic_compare_exchange_8:
	movq (%rsi), %rax
	lock
	cmpxchgq %rdx, (%rdi)
	je 1f
	movq %rax, (%rsi)
1:
	sete %al
	movzbl %al, %eax
	ret

/* T __atomic_fetch_OP_N(T *p, T v, int order): what *p was; __atomic_OP_fetch_N: what it is now */
.globl __atomic_fetch_add_4
__atomic_fetch_add_4:
	movl %esi, %eax
	lock
	xaddl %eax, (%rdi)
	ret

.globl __atomic_add_fetch_4
__atomic_add_fetch_4:
	movl %esi, %eax
	lock
	xaddl %eax, (%rdi)
	addl %esi, %eax
	ret

.globl __atomic_add_fetch_8
__atomic_add_fetch_8:
	movq %rsi, %rax
	lock
	xaddq %rax, (%rdi)
	addq %rsi, %rax
	ret

.globl __atomic_sub_fetch_4
__atomic_sub_fetch_4:
	movl %esi, %eax
	negl %eax
	lock
	xaddl %eax, (%rdi)
	subl %esi, %eax
	ret

.globl __atomic_sub_fetch_8
__atomic_sub_fetch_8:
	movq %rsi, %rax
	negq %rax
	lock
	xaddq %rax, (%rdi)
	subq %rsi, %rax
	ret

/* and and or have no xadd: a compare-exchange until no other CPU came between */
.globl __atomic_fetch_and_8
__atomic_fetch_and_8:
	movq (%rdi), %rax
1:
	movq %rax, %rcx
	andq %rsi, %rcx
	lock
	cmpxchgq %rcx, (%rdi)
	jne 1b
	ret

.globl __atomic_fetch_or_8
__atomic_fetch_or_8:
	movq (%rdi), %rax
1:
	movq %rax, %rcx
	orq %rsi, %rcx
	lock
	cmpxchgq %rcx, (%rdi)
	jne 1b
	ret

/* void __atomic_thread_fence(int order) */
.globl __atomic_thread_fence
__atomic_thread_fence:
	mfence
	ret
