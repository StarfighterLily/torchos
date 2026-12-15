/*
 * sys/wait.h. A child's end is a string in Torch: "" is 0, a number is
 * that status, a note it died of (interrupt, sys: trap: ...) a signal,
 * anything else 1 (wait.c). The status word is laid out as everywhere: the
 * exit status in bits 8-15, a signal in 0-6. libc's wait and waitpid are
 * Plan 9's, so these have symbols of their own (design.md, D17).
 */
#ifndef _APE_SYS_WAIT_H
#define _APE_SYS_WAIT_H

#include <sys/types.h>

#define WNOHANG		1
#define WUNTRACED	2

#define WIFEXITED(s)	(((s) & 0x7f) == 0)
#define WEXITSTATUS(s)	(((s) >> 8) & 0xff)
#define WIFSIGNALED(s)	(((s) & 0x7f) != 0)
#define WTERMSIG(s)	((s) & 0x7f)
#define WIFSTOPPED(s)	0
#define WSTOPSIG(s)	0

pid_t	wait(int*) __asm__("_ape_wait");
pid_t	waitpid(pid_t, int*, int) __asm__("_ape_waitpid");

#endif
