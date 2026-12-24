/*
 * qbefloat.h: included first by the host's build of QBE, as lib/libc/qsort.c
 * is linked into it, so that it answers as Torch's QBE does. QBE reads a
 * constant's float with fscanf("_%f") or ("_%lf"); the host's C library
 * reads "nan" as other bits than Torch's (MinGW's float NaN is 0x7fffffff,
 * Torch's 0x7fc00000, clang's __builtin_nanf("")), which made the host's
 * cproc build of musl's nan.c another object than Torch's. qbefloat.c
 * reads those two formats as ape's scanf does: the number's characters,
 * given to dtoa.c's strtod (third_party/dtoa, as ape has it), a float the
 * double cast as ape's strtof casts it.
 */
#include <stdio.h>

int	qbe_fscanf(FILE*, const char*, ...);
#define fscanf qbe_fscanf
