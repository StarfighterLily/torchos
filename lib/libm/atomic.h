/* atomic.h: of musl's, musl's fma.c wants only a_clz_64, the leading zero bits of a nonzero word */
#include <stdint.h>

static inline int
a_clz_64(uint64_t x)
{
	return __builtin_clzll(x);
}
