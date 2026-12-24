/*
 * stddef.h: C11's 7.19. ape's own, as are stdarg.h, stdint.h, stdbool.h,
 * limits.h and float.h: on Torch there are no compiler headers, and cproc
 * (D18) brings none. The types are the ones clang's give on Torch's two
 * machines (LP64; wchar_t is unsigned on AArch64, as its procedure call
 * standard says), so the host's builds don't change for having these.
 */
#ifndef _APE_STDDEF_H
#define _APE_STDDEF_H

typedef unsigned long	size_t;
typedef long		ptrdiff_t;
#ifdef __aarch64__
typedef unsigned int	wchar_t;
#else
typedef int		wchar_t;
#endif
/* 16, as clang's: malloc's alignment, and cproc's long double is only 8 (float.h) */
typedef struct {
	_Alignas(16) long long	__ll;
	long double	__ld;
} max_align_t;

#define NULL	((void*)0)
#define offsetof(s, m)	__builtin_offsetof(s, m)	/* as u.h's, word for word: a program may have both */

#endif
