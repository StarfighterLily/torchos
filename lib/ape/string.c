/*
 * string.c: the string functions C has and libc hasn't (libc's own, such
 * as strlen and strchr, are used as they are), and ctype's.
 */
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <ctype.h>
#include <wctype.h>

char*
strncpy(char *d, const char *s, size_t n)
{
	size_t i;

	for(i = 0; i < n && s[i] != 0; i++)
		d[i] = s[i];
	for(; i < n; i++)
		d[i] = 0;
	return d;
}

char*
strncat(char *d, const char *s, size_t n)
{
	char *p;

	p = d + strlen(d);
	while(n-- > 0 && *s != 0)
		*p++ = *s++;
	*p = 0;
	return d;
}

size_t
strnlen(const char *s, size_t n)
{
	size_t i;

	for(i = 0; i < n && s[i] != 0; i++)
		;
	return i;
}

char*
strndup(const char *s, size_t n)
{
	char *d;

	n = strnlen(s, n);
	if((d = malloc(n + 1)) == NULL)
		return NULL;
	memcpy(d, s, n);
	d[n] = 0;
	return d;
}

int
strcoll(const char *a, const char *b)
{
	return strcmp(a, b);
}

size_t
strxfrm(char *d, const char *s, size_t n)
{
	size_t len;

	len = strlen(s);
	if(n > 0){
		strncpy(d, s, n);
		d[n-1] = 0;
	}
	return len;
}

size_t
strspn(const char *s, const char *accept)
{
	const char *p;

	for(p = s; *p != 0 && strchr(accept, *p) != NULL; p++)
		;
	return p - s;
}

size_t
strcspn(const char *s, const char *reject)
{
	const char *p;

	for(p = s; *p != 0 && strchr(reject, *p) == NULL; p++)
		;
	return p - s;
}

char*
strpbrk(const char *s, const char *accept)
{
	s += strcspn(s, accept);
	return *s != 0 ? (char*)s : NULL;
}

char*
strtok_r(char *s, const char *sep, char **save)
{
	char *t;

	if(s == NULL)
		s = *save;
	s += strspn(s, sep);
	if(*s == 0){
		*save = s;
		return NULL;
	}
	t = s + strcspn(s, sep);
	if(*t != 0)
		*t++ = 0;
	*save = t;
	return s;
}

char*
strtok(char *s, const char *sep)
{
	static char *save;

	return strtok_r(s, sep, &save);
}

void*
memccpy(void *d, const void *s, int c, size_t n)
{
	unsigned char *dp;
	const unsigned char *sp;

	dp = d;
	sp = s;
	while(n-- > 0)
		if((*dp++ = *sp++) == (unsigned char)c)
			return dp;
	return NULL;
}

int
strcasecmp(const char *a, const char *b)
{
	int c, d;

	do{
		c = tolower((unsigned char)*a++);
		d = tolower((unsigned char)*b++);
	}while(c == d && c != 0);
	return c - d;
}

int
strncasecmp(const char *a, const char *b, size_t n)
{
	int c, d;

	if(n == 0)
		return 0;
	do{
		c = tolower((unsigned char)*a++);
		d = tolower((unsigned char)*b++);
	}while(--n > 0 && c == d && c != 0);
	return c - d;
}

/* ctype: ASCII */
int isascii(int c) { return c >= 0 && c < 0x80; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isalpha(int c) { return isupper(c) || islower(c); }
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
int isblank(int c) { return c == ' ' || c == '\t'; }
int iscntrl(int c) { return (c >= 0 && c < 0x20) || c == 0x7f; }
int isprint(int c) { return c >= 0x20 && c < 0x7f; }
int isgraph(int c) { return c > 0x20 && c < 0x7f; }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int tolower(int c) { return isupper(c) ? c + 'a' - 'A' : c; }
int toupper(int c) { return islower(c) ? c - 'a' + 'A' : c; }

/*
 * Wide characters: Latin-1's classes; case in Latin-1, Greek's and
 * Cyrillic's basic letters, by their blocks' layout (an upper case letter
 * and its lower are 32 or 80 apart, or neighbours).
 */
static int
latinupper(wint_t c)
{
	return (c >= 0xc0 && c <= 0xde && c != 0xd7) || (c >= 0x391 && c <= 0x3ab && c != 0x3a2) || (c >= 0x400 && c <= 0x42f);
}

static int
latinlower(wint_t c)
{
	return (c >= 0xdf && c <= 0xff && c != 0xf7) || (c >= 0x3b1 && c <= 0x3cb) || (c >= 0x430 && c <= 0x45f);
}

wint_t
towlower(wint_t c)
{
	if(c < 0x80)
		return tolower(c);
	if((c >= 0xc0 && c <= 0xde && c != 0xd7) || (c >= 0x391 && c <= 0x3ab && c != 0x3a2) || (c >= 0x410 && c <= 0x42f))
		return c + 32;
	if(c >= 0x400 && c <= 0x40f)
		return c + 80;
	return c;
}

wint_t
towupper(wint_t c)
{
	if(c < 0x80)
		return toupper(c);
	if((c >= 0xe0 && c <= 0xfe && c != 0xf7) || (c >= 0x3b1 && c <= 0x3cb && c != 0x3c2) || (c >= 0x430 && c <= 0x44f))
		return c - 32;
	if(c >= 0x450 && c <= 0x45f)
		return c - 80;
	return c;
}

int iswupper(wint_t c) { return c < 0x80 ? isupper(c) : latinupper(c); }
int iswlower(wint_t c) { return c < 0x80 ? islower(c) : latinlower(c); }
int iswalpha(wint_t c) { return c < 0x80 ? isalpha(c) : (latinupper(c) || latinlower(c) || c == 0xaa || c == 0xba); }
int iswdigit(wint_t c) { return c < 0x80 && isdigit(c); }
int iswxdigit(wint_t c) { return c < 0x80 && isxdigit(c); }
int iswalnum(wint_t c) { return iswalpha(c) || iswdigit(c); }
int iswspace(wint_t c) { return c < 0x80 ? isspace(c) : (c == 0x85 || c == 0xa0 || c == 0x2028 || c == 0x2029 || c == 0x3000); }
int iswblank(wint_t c) { return c < 0x80 ? isblank(c) : c == 0xa0; }
int iswcntrl(wint_t c) { return c < 0x80 ? iscntrl(c) : c < 0xa0; }
int iswprint(wint_t c) { return c < 0x80 ? isprint(c) : c >= 0xa0; }
int iswgraph(wint_t c) { return c < 0x80 ? isgraph(c) : (c > 0xa0 && !iswspace(c)); }
int iswpunct(wint_t c) { return c < 0x80 ? ispunct(c) : (iswgraph(c) && !iswalnum(c)); }
