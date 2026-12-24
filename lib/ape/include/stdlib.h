/*
 * stdlib.h. malloc, realloc, free, qsort, atoi and abort are libc's own;
 * getenv, putenv and strtol are POSIX's here (libc's getenv mallocs its
 * answer, its putenv takes two strings, its strtol doesn't stop at an
 * overflow), under symbols of their own (design.md, D17). The multibyte
 * functions are UTF-8's whatever the locale, as everything in Torch is.
 */
#ifndef _APE_STDLIB_H
#define _APE_STDLIB_H

#include <stddef.h>

#define EXIT_SUCCESS	0
#define EXIT_FAILURE	1
#define RAND_MAX	0x7fffffff
#define MB_CUR_MAX	4

typedef struct { int quot, rem; } div_t;
typedef struct { long quot, rem; } ldiv_t;
typedef struct { long long quot, rem; } lldiv_t;

void*	malloc(size_t);
void*	calloc(size_t, size_t);
void*	realloc(void*, size_t);
void	free(void*);

_Noreturn void	abort(void);
int	atexit(void (*)(void));
_Noreturn void	exit(int);
_Noreturn void	_Exit(int);

char*	getenv(const char*) __asm__("_ape_getenv");
int	setenv(const char*, const char*, int);
int	unsetenv(const char*);
int	putenv(char*) __asm__("_ape_putenv");
int	system(const char*);

double	atof(const char*);
int	atoi(const char*);
long	atol(const char*);
long long	atoll(const char*);
double	strtod(const char*, char**);
float	strtof(const char*, char**);
#if __SIZEOF_LONG_DOUBLE__ == 8
long double	strtold(const char*, char**) __asm__("strtod");	/* cproc's long double is double (float.h) */
#else
long double	strtold(const char*, char**);
#endif
long	strtol(const char*, char**, int) __asm__("_ape_strtol");
long long	strtoll(const char*, char**, int);
unsigned long	strtoul(const char*, char**, int);
unsigned long long	strtoull(const char*, char**, int);

int	rand(void);
void	srand(unsigned);
long	random(void);
void	srandom(unsigned);

void	qsort(void*, size_t, size_t, int (*)(const void*, const void*));
void*	bsearch(const void*, const void*, size_t, size_t, int (*)(const void*, const void*));

int	abs(int);
long	labs(long);
long long	llabs(long long);
div_t	div(int, int);
ldiv_t	ldiv(long, long);
lldiv_t	lldiv(long long, long long);

int	mblen(const char*, size_t);
int	mbtowc(wchar_t*, const char*, size_t);
int	wctomb(char*, wchar_t);
size_t	mbstowcs(wchar_t*, const char*, size_t);
size_t	wcstombs(char*, const wchar_t*, size_t);

int	mkstemp(char*);
char*	mktemp(char*);

#endif
