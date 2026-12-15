/*
 * wctype.h: wide characters are Unicode code points. The classes are
 * ASCII's and Latin-1's; case is changed in Latin-1, Greek and Cyrillic's
 * basic letters (ctype.c), and anything else is its own case.
 */
#ifndef _APE_WCTYPE_H
#define _APE_WCTYPE_H

#include <wchar.h>

int	iswalnum(wint_t);
int	iswalpha(wint_t);
int	iswblank(wint_t);
int	iswcntrl(wint_t);
int	iswdigit(wint_t);
int	iswgraph(wint_t);
int	iswlower(wint_t);
int	iswprint(wint_t);
int	iswpunct(wint_t);
int	iswspace(wint_t);
int	iswupper(wint_t);
int	iswxdigit(wint_t);
wint_t	towlower(wint_t);
wint_t	towupper(wint_t);

#endif
