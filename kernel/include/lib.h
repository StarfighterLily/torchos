/*
 * lib.h: the kernel's small C library (port/lib.c, port/print.c).
 *
 * print's format is C's printf subset, so the compiler checks every call:
 *	flags  - 0 #      width and .precision (or *)
 *	sizes  hh h l ll z
 *	verbs  d i u x X o c s p %
 * u64 and vlong are `long long` (%llu %lld %llx); uintptr and usize are
 * `long` (%lx %lu, or %p for a pointer).
 */
void*	memset(void*, int, usize);
void*	memmove(void*, const void*, usize);
void*	memcpy(void*, const void*, usize);
int	memcmp(const void*, const void*, usize);
usize	strlen(const char*);
int	strcmp(const char*, const char*);
int	strncmp(const char*, const char*, usize);
char*	strchr(const char*, int);
void*	memchr(const void*, int, usize);
int	runetochar(char*, Rune);	/* UTF-8 for a rune, up to UTFmax bytes; returns how many */
enum { UTFmax = 4 };

int	print(const char*, ...) __attribute__((format(printf, 1, 2)));
int	snprint(char*, usize, const char*, ...) __attribute__((format(printf, 3, 4)));
int	vsnprint(char*, usize, const char*, va_list);
