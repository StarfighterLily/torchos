/*
 * syscall.S: a stub per system call (docs/abi.md, "Making a call"): the
 * number in rax, the fourth argument moved from rcx (the C convention's)
 * to r10 (syscall's, since the instruction uses rcx), and back with the
 * result in rax.
 */

#define SYS(name, n) \
	.globl name; \
name: \
	movq	%rcx, %r10; \
	movl	$n, %eax; \
	syscall; \
	ret

.text
SYS(open, 1)
SYS(create, 2)
SYS(close, 3)
SYS(pread, 4)
SYS(pwrite, 5)
SYS(seek, 6)
SYS(remove, 7)
SYS(stat, 8)
SYS(fstat, 9)
SYS(wstat, 10)
SYS(fwstat, 11)
SYS(dup, 12)
SYS(pipe, 13)
SYS(chdir, 14)
SYS(fd2path, 15)
SYS(bind, 16)
SYS(mount, 17)
SYS(unmount, 18)
SYS(fversion, 19)
SYS(rfork, 21)
SYS(exec, 22)
SYS(exits, 23)
SYS(await, 24)
SYS(errstr, 25)
SYS(sleep, 28)
SYS(nsec, 30)
SYS(brk_, 31)		/* brk and sbrk are malloc.c's */
SYS(notify, 26)
SYS(noted, 27)
SYS(alarm, 29)
SYS(segattach_, 32)	/* -1 made nil by sys.c */
SYS(segdetach, 33)
SYS(segfree, 34)
SYS(rendezvous, 35)
SYS(semacquire, 36)
SYS(tsemacquire, 37)
SYS(semrelease, 38)
