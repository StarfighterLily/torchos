/*
 * u.h, the host's: Torch's types, so that a library of Torch's builds
 * for the host's tests (docs/build.md, "Host unit tests").
 */
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char		uchar;
typedef unsigned short		ushort;
typedef unsigned int		uint;
typedef long long		vlong;
typedef unsigned long long	uvlong;

typedef uint8_t			u8;
typedef uint16_t		u16;
typedef uint32_t		u32;
typedef unsigned long long	u64;
typedef int8_t			s8;
typedef int16_t			s16;
typedef int32_t			s32;

typedef uintptr_t		uintptr;
typedef size_t			usize;
typedef uint			Rune;

#define nil		((void*)0)
#define nelem(x)	(sizeof(x)/sizeof((x)[0]))
#define USED(x)		((void)(x))
#define noreturn	_Noreturn
