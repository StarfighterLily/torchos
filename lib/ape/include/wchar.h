/* wchar.h: the little of it ports use; wide characters are code points, multibyte is UTF-8 */
#ifndef _APE_WCHAR_H
#define _APE_WCHAR_H

#include <stddef.h>

#ifndef _APE_WINT_T
#define _APE_WINT_T
typedef int	wint_t;
#endif
#define WEOF	((wint_t)-1)

typedef struct { int state; } mbstate_t;

size_t	wcslen(const wchar_t*);
size_t	mbrtowc(wchar_t*, const char*, size_t, mbstate_t*);
size_t	wcrtomb(char*, wchar_t, mbstate_t*);
int	mbsinit(const mbstate_t*);
int	wcwidth(wchar_t);

#endif
