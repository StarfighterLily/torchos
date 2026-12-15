/*
 * start.S: where every program begins (docs/abi.md, "What a program
 * starts with"): argc in rdi, argv in rsi, the Tos in rdx, the stack
 * pointer 16-byte aligned. main returning is exits(nil).
 *
 * privalloc's area (Plan 9's _privates) is the first thing on the stack:
 * the stack is each process's own, at the same address in all of them,
 * so a process made with RFMEM shares everything but these words (and
 * starts with a copy of its parent's).
 */

.text
.globl _start
_start:
	movq	%rdx, _tos(%rip)
	movq	(%rsi), %rax
	movq	%rax, argv0(%rip)
	subq	$128, %rsp		/* Nprivate words, zero, keeping the alignment */
	movq	%rsp, _privates(%rip)
	xorl	%eax, %eax
	movl	$16, %ecx
1:
	movq	%rax, -8(%rsp,%rcx,8)	/* rdi and rsi are main's arguments: not rep stos */
	loop	1b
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
/* weak: a port with an argv0 of its own (cproc's util.c) makes it the one variable */
.weak argv0
argv0:
	.quad	0
.globl _privates
_privates:
	.quad	0
