/*
 * u.h: the types every kernel file starts from.
 *
 * Sizes are spelled out (u8..u64) because `long` means different things in
 * the two parents: 32 bits in Plan 9, 64 in the ELF ABIs Torch is built for.
 * There is deliberately no `ulong`.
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

typedef unsigned long		uintptr;	/* an address, virtual or physical */
typedef unsigned long		usize;		/* a size in bytes */
typedef uint			Rune;		/* a Unicode code point */

typedef __builtin_va_list	va_list;
#define va_start(v, l)	__builtin_va_start(v, l)
#define va_end(v)	__builtin_va_end(v)
#define va_arg(v, t)	__builtin_va_arg(v, t)

#define nil		((void*)0)
#define nelem(x)	(sizeof(x)/sizeof((x)[0]))
#define USED(x)		((void)(x))
#define offsetof(s, m)	__builtin_offsetof(s, m)

#define KB		1024ULL
#define MB		(1024ULL*KB)
#define GB		(1024ULL*MB)

#define noreturn	_Noreturn
