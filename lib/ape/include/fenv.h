/*
 * fenv.h: the floating-point environment, musl's (its fenv.s for each
 * architecture). The constants and fenv_t are the architecture's, from
 * musl's bits/fenv.h (third_party/musl/arch/ARCH, on ape's include path;
 * on Torch it's /$objtype/include/bits/fenv.h, design.md D18).
 */
#ifndef _APE_FENV_H
#define _APE_FENV_H

#include <bits/fenv.h>

int	feclearexcept(int);
int	fegetexceptflag(fexcept_t*, int);
int	feraiseexcept(int);
int	fesetexceptflag(const fexcept_t*, int);
int	fetestexcept(int);
int	fegetround(void);
int	fesetround(int);
int	fegetenv(fenv_t*);
int	feholdexcept(fenv_t*);
int	fesetenv(const fenv_t*);
int	feupdateenv(const fenv_t*);

#endif
