/*
 * string.h: what BearSSL (third_party/bearssl) includes from C's
 * library, for it and tls.c only. Torch's libc has these, as C has them
 * (libc.h); BearSSL's other includes are the compiler's own (stddef.h,
 * stdint.h, limits.h) or of systems it isn't built for here.
 */
#include <stddef.h>

void*	memset(void*, int, size_t);
void*	memmove(void*, const void*, size_t);
void*	memcpy(void*, const void*, size_t);
int	memcmp(const void*, const void*, size_t);
size_t	strlen(const char*);
