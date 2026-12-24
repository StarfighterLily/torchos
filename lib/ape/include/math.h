/*
 * math.h: libm, musl's (third_party/musl; design.md, D17), double and
 * float. The classification macros are the compiler's. Arithmetic is
 * SSE's or AArch64's, never x87's, so float_t and double_t are what they
 * say and nothing is evaluated wider.
 */
#ifndef _APE_MATH_H
#define _APE_MATH_H

typedef float	float_t;
typedef double	double_t;

#define HUGE_VAL	__builtin_huge_val()
#define HUGE_VALF	__builtin_huge_valf()
#define HUGE_VALL	__builtin_huge_vall()
#define INFINITY	__builtin_inff()
#define NAN		__builtin_nanf("")

#define FP_NAN		0
#define FP_INFINITE	1
#define FP_ZERO		2
#define FP_SUBNORMAL	3
#define FP_NORMAL	4

#define FP_ILOGB0	(-1-0x7fffffff)
#define FP_ILOGBNAN	(-1-0x7fffffff)

#define MATH_ERRNO	1
#define MATH_ERREXCEPT	2
#define math_errhandling	MATH_ERREXCEPT

#define fpclassify(x)	__builtin_fpclassify(FP_NAN, FP_INFINITE, FP_NORMAL, FP_SUBNORMAL, FP_ZERO, x)
#define isnan(x)	__builtin_isnan(x)
#define isinf(x)	__builtin_isinf(x)
#define isfinite(x)	__builtin_isfinite(x)
#define isnormal(x)	__builtin_isnormal(x)
#define signbit(x)	__builtin_signbit(x)
#define isgreater(x, y)	__builtin_isgreater(x, y)
#define isgreaterequal(x, y)	__builtin_isgreaterequal(x, y)
#define isless(x, y)	__builtin_isless(x, y)
#define islessequal(x, y)	__builtin_islessequal(x, y)
#define islessgreater(x, y)	__builtin_islessgreater(x, y)
#define isunordered(x, y)	__builtin_isunordered(x, y)

#define M_E		2.7182818284590452354
#define M_LOG2E		1.4426950408889634074
#define M_LOG10E	0.43429448190325182765
#define M_LN2		0.69314718055994530942
#define M_LN10		2.30258509299404568402
#define M_PI		3.14159265358979323846
#define M_PI_2		1.57079632679489661923
#define M_PI_4		0.78539816339744830962
#define M_1_PI		0.31830988618379067154
#define M_2_PI		0.63661977236758134308
#define M_2_SQRTPI	1.12837916709551257390
#define M_SQRT2		1.41421356237309504880
#define M_SQRT1_2	0.70710678118654752440

double	acos(double);
float	acosf(float);
double	acosh(double);
float	acoshf(float);
double	asin(double);
float	asinf(float);
double	asinh(double);
float	asinhf(float);
double	atan(double);
float	atanf(float);
double	atan2(double, double);
float	atan2f(float, float);
double	atanh(double);
float	atanhf(float);
double	cbrt(double);
float	cbrtf(float);
double	ceil(double);
float	ceilf(float);
double	copysign(double, double);
float	copysignf(float, float);
double	cos(double);
float	cosf(float);
double	cosh(double);
float	coshf(float);
double	erf(double);
float	erff(float);
double	erfc(double);
float	erfcf(float);
double	exp(double);
float	expf(float);
double	exp2(double);
float	exp2f(float);
double	exp10(double);
float	exp10f(float);
double	expm1(double);
float	expm1f(float);
double	fabs(double);
float	fabsf(float);
double	fdim(double, double);
float	fdimf(float, float);
double	floor(double);
float	floorf(float);
double	fma(double, double, double);
float	fmaf(float, float, float);
double	fmax(double, double);
float	fmaxf(float, float);
double	fmin(double, double);
float	fminf(float, float);
double	fmod(double, double);
float	fmodf(float, float);
double	frexp(double, int*);
float	frexpf(float, int*);
double	hypot(double, double);
float	hypotf(float, float);
int	ilogb(double);
int	ilogbf(float);
double	ldexp(double, int);
float	ldexpf(float, int);
double	lgamma(double);
float	lgammaf(float);
double	lgamma_r(double, int*);
float	lgammaf_r(float, int*);
long long	llrint(double);
long long	llrintf(float);
long long	llround(double);
long long	llroundf(float);
double	log(double);
float	logf(float);
double	log10(double);
float	log10f(float);
double	log1p(double);
float	log1pf(float);
double	log2(double);
float	log2f(float);
double	logb(double);
float	logbf(float);
long	lrint(double);
long	lrintf(float);
long	lround(double);
long	lroundf(float);
double	modf(double, double*);
float	modff(float, float*);
double	nan(const char*);
float	nanf(const char*);
double	nearbyint(double);
float	nearbyintf(float);
double	nextafter(double, double);
float	nextafterf(float, float);
#if __SIZEOF_LONG_DOUBLE__ == 8
/*
 * cproc's long double is double (float.h), libm's is clang's: nexttoward
 * is then nextafter, and nexttowardf, which has no double twin, is left
 * out rather than given what it doesn't expect.
 */
double	nexttoward(double, long double) __asm__("nextafter");
#else
double	nexttoward(double, long double);
float	nexttowardf(float, long double);
#endif
double	pow(double, double);
float	powf(float, float);
double	remainder(double, double);
float	remainderf(float, float);
double	remquo(double, double, int*);
float	remquof(float, float, int*);
double	rint(double);
float	rintf(float);
double	round(double);
float	roundf(float);
double	scalbln(double, long);
float	scalblnf(float, long);
double	scalbn(double, int);
float	scalbnf(float, int);
double	sin(double);
float	sinf(float);
void	sincos(double, double*, double*);
void	sincosf(float, float*, float*);
double	sinh(double);
float	sinhf(float);
double	sqrt(double);
float	sqrtf(float);
double	tan(double);
float	tanf(float);
double	tanh(double);
float	tanhf(float);
double	tgamma(double);
float	tgammaf(float);
double	trunc(double);
float	truncf(float);

/* XSI's and BSD's */
extern int	signgam;
double	j0(double);
float	j0f(float);
double	j1(double);
float	j1f(float);
double	jn(int, double);
float	jnf(int, float);
double	y0(double);
float	y0f(float);
double	y1(double);
float	y1f(float);
double	yn(int, double);
float	ynf(int, float);
int	finite(double);
int	finitef(float);
double	significand(double);
float	significandf(float);
double	scalb(double, double);
float	scalbf(float, float);
double	drem(double, double);
float	dremf(float, float);
double	pow10(double);
float	pow10f(float);

/* musl's helpers, which its own code calls */
int	__fpclassify(double);
int	__fpclassifyf(float);
int	__signbit(double);
int	__signbitf(float);

#endif
