/*
 * u.h: the types every Torch program starts from, as the kernel's
 * (kernel/include/u.h): sizes spelled out, no ulong.
 */
typedef unsigned char		uchar;
typedef unsigned short		ushort;
typedef unsigned int		uint;
typedef long long		vlong;
typedef unsigned long long	uvlong;

typedef unsigned char		u8;
typedef unsigned short		u16;
typedef unsigned int		u32;
typedef unsigned long long	u64;
typedef signed char		s8;
typedef short			s16;
typedef int			s32;
typedef long long		s64;

typedef unsigned long		uintptr;
typedef unsigned long		usize;
typedef uint			Rune;

typedef __builtin_va_list	va_list;
#define va_start(v, l)	__builtin_va_start(v, l)
#define va_end(v)	__builtin_va_end(v)
#define va_arg(v, t)	__builtin_va_arg(v, t)

#define nil		((void*)0)
#define nelem(x)	(sizeof(x)/sizeof((x)[0]))
#define USED(x)		((void)(x))
#define offsetof(s, m)	__builtin_offsetof(s, m)

#define noreturn	_Noreturn
