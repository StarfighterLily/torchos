/*
 * setjmp.h: libc's setjmp and longjmp, whose jmp_buf this is (21 words:
 * lib/libc/include/libc.h). Notes don't change a mask, so the sig forms
 * are the same.
 */
#ifndef _APE_SETJMP_H
#define _APE_SETJMP_H

typedef unsigned long	jmp_buf[21];
typedef unsigned long	sigjmp_buf[21];

int	setjmp(jmp_buf) __attribute__((returns_twice));
_Noreturn void	longjmp(jmp_buf, int);
#define _setjmp(b)		setjmp(b)
#define _longjmp(b, v)		longjmp(b, v)
#define sigsetjmp(b, s)		setjmp(b)
#define siglongjmp(b, v)	longjmp(b, v)

#endif
