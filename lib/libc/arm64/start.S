/*
 * start.S: where every program begins (docs/abi.md, "What a program
 * starts with"): argc in x0, argv in x1, the Tos in x2, the stack
 * pointer 16-byte aligned. main returning is exits(nil).
 *
 * privalloc's area (Plan 9's _privates) is the first thing on the stack,
 * as on x86-64 (lib/libc/x86_64/start.S says why).
 */

.text
.globl _start
_start:
	adrp	x9, _tos
	str	x2, [x9, :lo12:_tos]
	ldr	x10, [x1]
	adrp	x9, argv0
	str	x10, [x9, :lo12:argv0]
	sub	sp, sp, #128		/* Nprivate words, zero */
	mov	x9, sp
	adrp	x10, _privates
	str	x9, [x10, :lo12:_privates]
	stp	xzr, xzr, [sp, #0]
	stp	xzr, xzr, [sp, #16]
	stp	xzr, xzr, [sp, #32]
	stp	xzr, xzr, [sp, #48]
	stp	xzr, xzr, [sp, #64]
	stp	xzr, xzr, [sp, #80]
	stp	xzr, xzr, [sp, #96]
	stp	xzr, xzr, [sp, #112]
	mov	x29, #0			/* the outermost frame */
	mov	x30, #0
	bl	main
	mov	x0, #0
	bl	exits
	udf	#0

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
