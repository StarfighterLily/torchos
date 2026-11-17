/*
 * start.S: where every program begins (docs/abi.md, "What a program
 * starts with"): argc in rdi, argv in rsi, the Tos in rdx, the stack
 * pointer 16-byte aligned. main returning is exits(nil).
 */

.text
.globl _start
_start:
	movq	%rdx, _tos(%rip)
	movq	(%rsi), %rax
	movq	%rax, argv0(%rip)
	xorl	%ebp, %ebp		/* the outermost frame */
	call	main
	xorl	%edi, %edi
	call	exits
	ud2

.bss
.balign 8
.globl _tos
_tos:
	.quad	0
.globl argv0
argv0:
	.quad	0
