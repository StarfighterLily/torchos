/* atomic.h: of musl's, musl's fma.c wants only a_clz_64, the leading zero bits of a nonzero word */
#include <stdint.h>

static inline int
a_clz_64(uint64_t x)
{
#ifdef __clang__
	return __builtin_clzll(x);
#else
	/* cproc has no __builtin_clzll (D18): halve the word that's left until it's one bit */
	int n, s;

	n = 0;
	for(s = 32; s > 0; s >>= 1)
		if((x >> (64 - s)) == 0){
			n += s;
			x <<= s;
		}
	return n;
#endif
}
