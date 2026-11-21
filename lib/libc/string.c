#include <u.h>
#include <libc.h>

/*
 * Memory and strings. The compiler calls memset, memcpy and memmove by
 * name, so they exist even where a program doesn't ask for them. The
 * word-at-a-time copies are the kernel's (kernel/port/lib.c).
 */

typedef u64 __attribute__((may_alias)) Word;

enum {
	Wsize = sizeof(Word),
};

void*
memset(void *p, int c, usize n)
{
	uchar *d;
	Word w;

	d = p;
	for(; n > 0 && ((uintptr)d & (Wsize-1)) != 0; n--)
		*d++ = c;
	w = (uchar)c * 0x0101010101010101ULL;
	for(; n >= Wsize; n -= Wsize, d += Wsize)
		*(Word*)d = w;
	for(; n > 0; n--)
		*d++ = c;
	return p;
}

void*
memmove(void *dst, const void *src, usize n)
{
	uchar *d;
	const uchar *s;
	int aligned;

	d = dst;
	s = src;
	aligned = (((uintptr)d ^ (uintptr)s) & (Wsize-1)) == 0;
	if(d <= s || d >= s+n){
		if(aligned){
			for(; n > 0 && ((uintptr)d & (Wsize-1)) != 0; n--)
				*d++ = *s++;
			for(; n >= Wsize; n -= Wsize, d += Wsize, s += Wsize)
				*(Word*)d = *(const Word*)s;
		}
		while(n-- > 0)
			*d++ = *s++;
	}else{
		d += n;
		s += n;
		if(aligned){
			for(; n > 0 && ((uintptr)d & (Wsize-1)) != 0; n--)
				*--d = *--s;
			for(; n >= Wsize; n -= Wsize){
				d -= Wsize;
				s -= Wsize;
				*(Word*)d = *(const Word*)s;
			}
		}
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

void*
memchr(const void *p, int c, usize n)
{
	const uchar *s;

	for(s = p; n > 0; s++, n--)
		if(*s == (uchar)c)
			return (void*)s;
	return nil;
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
	for(; *a == *b; a++, b++)
		if(*a == 0)
			return 0;
	return (uchar)*a < (uchar)*b ? -1 : 1;
}

int
strncmp(const char *a, const char *b, usize n)
{
	for(; n > 0; n--, a++, b++){
		if(*a != *b)
			return (uchar)*a < (uchar)*b ? -1 : 1;
		if(*a == 0)
			return 0;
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

char*
strrchr(const char *s, int c)
{
	const char *r;

	r = nil;
	for(;; s++){
		if(*s == (char)c)
			r = s;
		if(*s == 0)
			return (char*)r;
	}
}

char*
strcpy(char *d, const char *s)
{
	char *p;

	for(p = d; (*p = *s) != 0; p++, s++)
		;
	return d;
}

char*
strecpy(char *d, char *e, const char *s)
{
	if(d >= e)
		return d;
	while(d < e-1 && *s != 0)
		*d++ = *s++;
	*d = 0;
	return d;
}

long
strtol(const char *s, char **end, int base)
{
	long v;
	int neg, d;

	while(*s == ' ' || *s == '\t' || *s == '\n')
		s++;
	neg = 0;
	if(*s == '-' || *s == '+')
		neg = *s++ == '-';
	if(base == 0){
		base = 10;
		if(s[0] == '0'){
			base = 8;
			if(s[1] == 'x' || s[1] == 'X'){
				base = 16;
				s += 2;
			}
		}
	}else if(base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
		s += 2;
	for(v = 0;; s++){
		if(*s >= '0' && *s <= '9')
			d = *s - '0';
		else if(*s >= 'a' && *s <= 'z')
			d = *s - 'a' + 10;
		else if(*s >= 'A' && *s <= 'Z')
			d = *s - 'A' + 10;
		else
			break;
		if(d >= base)
			break;
		v = v*base + d;
	}
	if(end != nil)
		*end = (char*)s;
	return neg ? -v : v;
}

int
atoi(const char *s)
{
	return strtol(s, nil, 10);
}

char*
strstr(const char *s, const char *t)
{
	usize n;

	n = strlen(t);
	for(; *s != 0; s++)
		if(strncmp(s, t, n) == 0)
			return (char*)s;
	return n == 0 ? (char*)s : nil;
}

char*
strdup(const char *s)
{
	char *d;
	usize n;

	n = strlen(s) + 1;
	if((d = malloc(n)) == nil)
		return nil;
	memmove(d, s, n);
	return d;
}

char*
strcat(char *d, const char *s)
{
	strcpy(d + strlen(d), s);
	return d;
}

/*
 * Split s in place at any of the bytes in sep, up to max fields.
 * With multi set, runs of separators count as one and leading ones
 * are skipped (Plan 9's getfields).
 */
int
getfields(char *s, char **f, int max, int multi, const char *sep)
{
	int n;

	n = 0;
	if(multi)
		while(*s != 0 && strchr(sep, *s) != nil)
			s++;
	while(n < max && *s != 0){
		f[n++] = s;
		while(*s != 0 && strchr(sep, *s) == nil)
			s++;
		if(*s == 0)
			break;
		*s++ = 0;
		if(multi)
			while(*s != 0 && strchr(sep, *s) != nil)
				s++;
	}
	return n;
}

/*
 * Split s in place into words at blanks, as rc would quote them: inside
 * '', blanks are kept and '' is one quote (the kernel's await message
 * quotes this way).
 */
int
tokenize(char *s, char **f, int max)
{
	char *d;
	int n, q;

	n = 0;
	for(;;){
		while(*s == ' ' || *s == '\t' || *s == '\n')
			s++;
		if(*s == 0 || n >= max)
			break;
		f[n++] = d = s;
		q = 0;
		for(; *s != 0; s++){
			if(*s == '\''){
				if(q && s[1] == '\''){
					*d++ = *++s;
					continue;
				}
				q = !q;
				continue;
			}
			if(!q && (*s == ' ' || *s == '\t' || *s == '\n'))
				break;
			*d++ = *s;
		}
		if(*s != 0)
			s++;
		*d = 0;
	}
	return n;
}
