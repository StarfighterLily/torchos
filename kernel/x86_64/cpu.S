/*
 * cpu.S: the instructions C has no word for, each a function (io.h,
 * fns.h, archfns.h). The kernel has no inline assembly, since cproc,
 * which builds it too, has none (design.md D18), as Plan 9's kernels have
 * none. Each is a leaf, called by the System V ABI: arguments in rdi,
 * rsi, rdx, rcx, r8 and r9, the result in rax; rbx, rbp and r12-r15 kept.
 * A value narrower than 32 bits is returned zero-extended to 32, as clang
 * takes it (and QBE does no harm by).
 * Those that can trap (a register a CPU hasn't, memory that isn't
 * there, the traps on purpose) keep a frame, so that a panic's backtrace
 * names the function that called them (panic.c walks rbp from the trap's).
 */

.text

/*
 * The caller's frame (archfns.h): every function the kernel has keeps one
 * (clang's -fno-omit-frame-pointer; QBE's for any that calls), rbp at its
 * caller's rbp, and above that its return address. These, leaves with no
 * frame of their own, see the caller's rbp as it is.
 */
.globl getcallerpc
getcallerpc:
	movq 8(%rbp), %rax
	ret

.globl getfp
getfp:
	movq %rbp, %rax
	ret

/* port I/O: inb(port) outb(port, v) and the 16- and 32-bit ones */
.globl inb
inb:
	movl %edi, %edx
	xorl %eax, %eax
	inb %dx, %al
	ret

.globl outb
outb:
	movl %edi, %edx
	movl %esi, %eax
	outb %al, %dx
	ret

.globl inw
inw:
	movl %edi, %edx
	xorl %eax, %eax
	inw %dx, %ax
	ret

.globl outw
outw:
	movl %edi, %edx
	movl %esi, %eax
	outw %ax, %dx
	ret

.globl inl
inl:
	movl %edi, %edx
	inl %dx, %eax
	ret

.globl outl
outl:
	movl %edi, %edx
	movl %esi, %eax
	outl %eax, %dx
	ret

/*
 * Memory that must be reached through the accumulator, at exactly this
 * width: AMD's family 10h to 15h reach their northbridge's configuration
 * registers by ECAM only so (pci.c, uacpi.c), a plain mov to or from al,
 * ax, eax or rax (AMD's BKDG; not movzx). axread8(p) axwrite8(p, v)...
 */
.globl axread8
axread8:
	pushq %rbp
	movq %rsp, %rbp
	xorl %eax, %eax
	movb (%rdi), %al
	popq %rbp
	ret

.globl axwrite8
axwrite8:
	pushq %rbp
	movq %rsp, %rbp
	movl %esi, %eax
	movb %al, (%rdi)
	popq %rbp
	ret

.globl axread16
axread16:
	pushq %rbp
	movq %rsp, %rbp
	xorl %eax, %eax
	movw (%rdi), %ax
	popq %rbp
	ret

.globl axwrite16
axwrite16:
	pushq %rbp
	movq %rsp, %rbp
	movl %esi, %eax
	movw %ax, (%rdi)
	popq %rbp
	ret

.globl axread32
axread32:
	pushq %rbp
	movq %rsp, %rbp
	movl (%rdi), %eax
	popq %rbp
	ret

.globl axwrite32
axwrite32:
	pushq %rbp
	movq %rsp, %rbp
	movl %esi, %eax
	movl %eax, (%rdi)
	popq %rbp
	ret

.globl axread64
axread64:
	pushq %rbp
	movq %rsp, %rbp
	movq (%rdi), %rax
	popq %rbp
	ret

.globl axwrite64
axwrite64:
	pushq %rbp
	movq %rsp, %rbp
	movq %rsi, %rax
	movq %rax, (%rdi)
	popq %rbp
	ret

/* a moment's rest in a loop that waits for another CPU */
.globl pause
pause:
	pause
	ret

.globl invlpg
invlpg:
	invlpg (%rdi)
	ret

/* every cache written back and emptied (mtrr.c) */
.globl wbinvd
wbinvd:
	wbinvd
	ret

/* cpuid(leaf, sub, &a, &b, &c, &d) */
.globl cpuid
cpuid:
	pushq %rbx
	movq %rdx, %r10
	movq %rcx, %r11
	movl %edi, %eax
	movl %esi, %ecx
	cpuid
	movl %eax, (%r10)
	movl %ebx, (%r11)
	movl %ecx, (%r8)
	movl %edx, (%r9)
	popq %rbx
	ret

/* rdmsr(msr) wrmsr(msr, v): edx:eax */
.globl rdmsr
rdmsr:
	pushq %rbp
	movq %rsp, %rbp
	movl %edi, %ecx
	rdmsr
	shlq $32, %rdx
	orq %rdx, %rax
	popq %rbp
	ret

.globl wrmsr
wrmsr:
	pushq %rbp
	movq %rsp, %rbp
	movl %edi, %ecx
	movl %esi, %eax
	movq %rsi, %rdx
	shrq $32, %rdx
	wrmsr
	popq %rbp
	ret

.globl rdtsc
rdtsc:
	rdtsc
	shlq $32, %rdx
	orq %rdx, %rax
	ret

/* the control registers */
.globl getcr0
getcr0:
	movq %cr0, %rax
	ret

.globl putcr0
putcr0:
	movq %rdi, %cr0
	ret

.globl getcr2
getcr2:
	movq %cr2, %rax
	ret

.globl getcr3
getcr3:
	movq %cr3, %rax
	ret

.globl putcr3
putcr3:
	movq %rdi, %cr3
	ret

.globl getcr4
getcr4:
	movq %cr4, %rax
	ret

.globl putcr4
putcr4:
	movq %rdi, %cr4
	ret

/* the task register and the IDT (trap.c): ltr(selector), lidt(&tabptr) */
.globl ltr
ltr:
	ltr %di
	ret

.globl lidt
lidt:
	lidt (%rdi)
	ret

/*
 * fpuon: the x87 and SSE usable, first thing on every CPU: CR0's MP set
 * (wait honours TS), EM and TS clear, CR4's OSFXSR (fxsave and SSE) and
 * OSXMMEXCPT (SIMD exceptions as #XM) set (SDM vol. 3A, 2.5). QBE's
 * variadic functions store xmm0-7 whatever the call (design.md D18), so
 * no C may run before it: an SSE instruction is #UD until then.
 */
.globl fpuon
fpuon:
	movq %cr0, %rax
	orq $0x2, %rax
	andq $-0xd, %rax
	movq %rax, %cr0
	movq %cr4, %rax
	orq $0x600, %rax
	movq %rax, %cr4
	ret

/* the x87 and SSE: their registers to and from 512 bytes aligned to 16 (arch.c) */
.globl fninit
fninit:
	fninit
	ret

.globl fpusave
fpusave:
	pushq %rbp
	movq %rsp, %rbp
	fxsave64 (%rdi)
	popq %rbp
	ret

.globl fpurestore
fpurestore:
	pushq %rbp
	movq %rsp, %rbp
	fxrstor64 (%rdi)
	popq %rbp
	ret

/* rdrand64(&v): 1 if the CPU had a number for v (carry set), else 0 */
.globl rdrand64
rdrand64:
	rdrand %rax
	jnc 1f
	movq %rax, (%rdi)
	movl $1, %eax
	ret
1:
	xorl %eax, %eax
	ret

/* interrupts: splhi returns whether they were on (RFLAGS.IF, bit 9) */
.globl splhi
splhi:
	pushfq
	popq %rax
	cli
	shrq $9, %rax
	andl $1, %eax
	ret

.globl spllo
spllo:
	sti
	ret

.globl splx
splx:
	testl %edi, %edi
	jz 1f
	sti
	ret
1:
	cli
	ret

/* sti takes effect after the next instruction, so an interrupt can't come between it and hlt */
.globl archidle
archidle:
	sti
	hlt
	ret

.globl archhalt
archhalt:
	cli
	hlt
	jmp archhalt

/* the self-tests' mistakes on purpose: a breakpoint, an undefined instruction */
.globl archbreak
archbreak:
	pushq %rbp
	movq %rsp, %rbp
	int3
	popq %rbp
	ret

.globl archillegal
archillegal:
	pushq %rbp
	movq %rsp, %rbp
	ud2
	popq %rbp
	ret

/* a trap with no IDT is a triple fault, which resets the CPU (archreset's last resort) */
.globl triplefault
triplefault:
	lidt noidt(%rip)
	int3
	jmp archhalt

.bss
.balign 16
noidt:
	.zero 16
