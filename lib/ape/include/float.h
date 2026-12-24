/*
 * float.h: C11's 5.2.4.2.2. float and double are IEEE 754's binary32 and
 * binary64 on both machines; long double is the x87's 80-bit format on
 * x86-64 and binary128 on AArch64, as each procedure call standard has it,
 * for clang. cproc's long double is double (QBE has nothing wider: D18),
 * which its driver says with __SIZEOF_LONG_DOUBLE__ 8, as clang says its
 * 16. The numbers are clang's own. FLT_EVAL_METHOD is the compiler's: clang
 * predefines it, and cproc's driver gives it as cproc's configure does.
 */
#ifndef _APE_FLOAT_H
#define _APE_FLOAT_H

#define FLT_RADIX	2
#define FLT_ROUNDS	1
#define FLT_EVAL_METHOD	__FLT_EVAL_METHOD__
#define FLT_HAS_SUBNORM	1
#define DBL_HAS_SUBNORM	1
#define LDBL_HAS_SUBNORM	1

#define FLT_MANT_DIG	24
#define FLT_DIG	6
#define FLT_DECIMAL_DIG	9
#define FLT_MIN_EXP	(-125)
#define FLT_MIN_10_EXP	(-37)
#define FLT_MAX_EXP	128
#define FLT_MAX_10_EXP	38
#define FLT_MAX	3.40282347e+38F
#define FLT_EPSILON	1.19209290e-7F
#define FLT_MIN	1.17549435e-38F
#define FLT_TRUE_MIN	1.40129846e-45F

#define DBL_MANT_DIG	53
#define DBL_DIG	15
#define DBL_DECIMAL_DIG	17
#define DBL_MIN_EXP	(-1021)
#define DBL_MIN_10_EXP	(-307)
#define DBL_MAX_EXP	1024
#define DBL_MAX_10_EXP	308
#define DBL_MAX	1.7976931348623157e+308
#define DBL_EPSILON	2.2204460492503131e-16
#define DBL_MIN	2.2250738585072014e-308
#define DBL_TRUE_MIN	4.9406564584124654e-324

#if __SIZEOF_LONG_DOUBLE__ == 8
#define LDBL_MANT_DIG	DBL_MANT_DIG
#define LDBL_DIG	DBL_DIG
#define LDBL_DECIMAL_DIG	DBL_DECIMAL_DIG
#define LDBL_MIN_EXP	DBL_MIN_EXP
#define LDBL_MIN_10_EXP	DBL_MIN_10_EXP
#define LDBL_MAX_EXP	DBL_MAX_EXP
#define LDBL_MAX_10_EXP	DBL_MAX_10_EXP
#define LDBL_MAX	1.7976931348623157e+308L
#define LDBL_EPSILON	2.2204460492503131e-16L
#define LDBL_MIN	2.2250738585072014e-308L
#define LDBL_TRUE_MIN	4.9406564584124654e-324L
#define DECIMAL_DIG	17
#elif defined(__aarch64__)
#define LDBL_MIN_EXP	(-16381)
#define LDBL_MIN_10_EXP	(-4931)
#define LDBL_MAX_EXP	16384
#define LDBL_MAX_10_EXP	4932
#define LDBL_MANT_DIG	113
#define LDBL_DIG	33
#define LDBL_DECIMAL_DIG	36
#define LDBL_MAX	1.18973149535723176508575932662800702e+4932L
#define LDBL_EPSILON	1.92592994438723585305597794258492732e-34L
#define LDBL_MIN	3.36210314311209350626267781732175260e-4932L
#define LDBL_TRUE_MIN	6.47517511943802511092443895822764655e-4966L
#define DECIMAL_DIG	36
#else
#define LDBL_MIN_EXP	(-16381)
#define LDBL_MIN_10_EXP	(-4931)
#define LDBL_MAX_EXP	16384
#define LDBL_MAX_10_EXP	4932
#define LDBL_MANT_DIG	64
#define LDBL_DIG	18
#define LDBL_DECIMAL_DIG	21
#define LDBL_MAX	1.18973149535723176502e+4932L
#define LDBL_EPSILON	1.08420217248550443401e-19L
#define LDBL_MIN	3.36210314311209350626e-4932L
#define LDBL_TRUE_MIN	3.64519953188247460253e-4951L
#define DECIMAL_DIG	21
#endif

#endif
