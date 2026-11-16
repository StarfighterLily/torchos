#include "u.h"
#include "lib.h"

/*
 * The compiler calls memset, memcpy and memmove by name for structure
 * assignments, so these exist even where nothing in the source asks for them.
 */

void*
memset(void *p, int c, usize n)
{
	uchar *d;

	for(d = p; n > 0; n--)
		*d++ = c;
	return p;
}

void*
memmove(void *dst, const void *src, usize n)
{
	uchar *d;
	const uchar *s;

	d = dst;
	s = src;
	if(d <= s || d >= s+n){
		while(n-- > 0)
			*d++ = *s++;
	}else{
		d += n;
		s += n;
		while(n-- > 0)
			*--d = *--s;
	}
	return dst;
}

void*
memcpy(void *dst, const void *src, usize n)
{
	return memmove(dst, src, n);
}

int
memcmp(const void *a, const void *b, usize n)
{
	const uchar *p, *q;

	for(p = a, q = b; n > 0; n--, p++, q++)
		if(*p != *q)
			return *p < *q ? -1 : 1;
	return 0;
}

usize
strlen(const char *s)
{
	const char *p;

	for(p = s; *p != 0; p++)
		;
	return p - s;
}

int
strcmp(const char *a, const char *b)
{
	for(; *a != 0 && *a == *b; a++, b++)
		;
	return (uchar)*a - (uchar)*b;
}

int
strncmp(const char *a, const char *b, usize n)
{
	for(; n > 0; n--, a++, b++){
		if(*a != *b)
			return (uchar)*a - (uchar)*b;
		if(*a == 0)
			break;
	}
	return 0;
}

char*
strchr(const char *s, int c)
{
	for(;; s++){
		if(*s == (char)c)
			return (char*)s;
		if(*s == 0)
			return nil;
	}
}

int
runetochar(char *s, Rune r)
{
	if(r < 0x80){
		s[0] = r;
		return 1;
	}
	if(r < 0x800){
		s[0] = 0xc0 | r >> 6;
		s[1] = 0x80 | (r & 0x3f);
		return 2;
	}
	if(r < 0x10000){
		s[0] = 0xe0 | r >> 12;
		s[1] = 0x80 | (r >> 6 & 0x3f);
		s[2] = 0x80 | (r & 0x3f);
		return 3;
	}
	s[0] = 0xf0 | (r >> 18 & 0x07);
	s[1] = 0x80 | (r >> 12 & 0x3f);
	s[2] = 0x80 | (r >> 6 & 0x3f);
	s[3] = 0x80 | (r & 0x3f);
	return 4;
}
