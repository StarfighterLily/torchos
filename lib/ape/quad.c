/*
 * quad.c: AArch64's long double is IEEE 754's binary128, which the
 * compiler converts to and from double by calling compiler-rt's helpers.
 * Torch links no compiler-rt, so here are the two ape needs (printf's %Lf
 * reads a long double, strtold returns one), on the bits: widening is
 * exact; narrowing rounds to nearest, ties to even, as the hardware
 * would. On x86-64 long double is the x87's, converted by instructions.
 */
#include <stdint.h>

#if __LDBL_MANT_DIG__ == 113

typedef unsigned __int128 u128;

long double	__extenddftf2(double);
double	__trunctfdf2(long double);

long double
__extenddftf2(double d)
{
	union { double d; uint64_t u; } a;
	union { long double q; u128 u; } r;
	uint64_t sign, exp, man;
	int sh;

	a.d = d;
	sign = a.u >> 63;
	exp = (a.u >> 52) & 0x7ff;
	man = a.u & ((1ULL<<52) - 1);
	if(exp == 0x7ff)
		exp = 0x7fff;	/* infinity, or NaN with its payload */
	else if(exp != 0)
		exp += 16383 - 1023;
	else if(man != 0){
		/* a subnormal double is a normal quad: its top bit becomes the implicit one */
		sh = __builtin_clzll(man) - 11;
		man = (man << sh) & ((1ULL<<52) - 1);
		exp = 16383 - 1022 - sh;
	}
	r.u = (u128)sign << 127 | (u128)exp << 112 | (u128)man << 60;
	return r.q;
}

double
__trunctfdf2(long double q)
{
	union { long double q; u128 u; } a;
	union { double d; uint64_t u; } r;
	u128 man, m, rem, half;
	uint64_t sign, bits;
	int64_t e;
	int shift;

	a.q = q;
	sign = (uint64_t)(a.u >> 127) << 63;
	e = (int64_t)((a.u >> 112) & 0x7fff);
	man = a.u & (((u128)1 << 112) - 1);
	if(e == 0x7fff){
		r.u = sign | 0x7ffULL << 52 | (man != 0 ? 1ULL << 51 | (uint64_t)(man >> 60) : 0);
		return r.d;
	}
	e = e - 16383 + 1023;
	if(e >= 0x7ff){
		r.u = sign | 0x7ffULL << 52;
		return r.d;
	}
	if(e > 0){
		bits = (uint64_t)e << 52 | (uint64_t)(man >> 60);
		rem = man & (((u128)1 << 60) - 1);
		half = (u128)1 << 59;
	}else{
		/* to a subnormal, or to zero: the implicit one made explicit and shifted down */
		shift = 61 - e;
		if(e == -16383 + 1023 || shift > 114){
			r.u = sign;
			return r.d;
		}
		m = man | (u128)1 << 112;
		bits = (uint64_t)(m >> shift);
		rem = m & (((u128)1 << shift) - 1);
		half = (u128)1 << (shift - 1);
	}
	if(rem > half || (rem == half && (bits & 1)))
		bits++;		/* a carry out of the fraction goes on into the exponent, as it should */
	r.u = sign | bits;
	return r.d;
}

#endif
