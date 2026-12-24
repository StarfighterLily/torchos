/*
 * stdlib.c: the conversions, arithmetic, random numbers, searching and
 * UTF-8 that libc hasn't, or has differently. strtod is dtoa.c's.
 */
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <errno.h>
#include <ctype.h>
#include <wchar.h>
#include <inttypes.h>

/*
 * The digits of a number in base 2-36 (0: as C writes it), stopping at
 * the first that isn't one: the magnitude, saturated at max, and whether
 * it overflowed. *end is s if there were no digits at all.
 */
static unsigned long long
digits(const char *s, char **end, int base, unsigned long long max, int *neg, int *over)
{
	const char *p, *start;
	unsigned long long v;
	int d;

	p = s;
	while(isspace((unsigned char)*p))
		p++;
	*neg = 0;
	*over = 0;
	if(*p == '-' || *p == '+')
		*neg = *p++ == '-';
	if((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && isxdigit((unsigned char)p[2])){
		p += 2;
		base = 16;
	}else if(base == 0)
		base = p[0] == '0' ? 8 : 10;
	if(base < 2 || base > 36){
		errno = EINVAL;
		if(end != NULL)
			*end = (char*)s;
		return 0;
	}
	start = p;
	v = 0;
	for(;; p++){
		if(*p >= '0' && *p <= '9')
			d = *p - '0';
		else if(*p >= 'a' && *p <= 'z')
			d = *p - 'a' + 10;
		else if(*p >= 'A' && *p <= 'Z')
			d = *p - 'A' + 10;
		else
			break;
		if(d >= base)
			break;
		if(v > (max - d) / base){
			*over = 1;
			v = max;
		}else if(!*over)
			v = v*base + d;
	}
	if(end != NULL)
		*end = (char*)(p == start ? s : p);
	return v;
}

long
strtol(const char *s, char **end, int base)
{
	unsigned long long v;
	int neg, over;

	v = digits(s, end, base, (unsigned long long)LONG_MAX + 1, &neg, &over);
	if(over || (!neg && v > LONG_MAX)){
		errno = ERANGE;
		return neg ? LONG_MIN : LONG_MAX;
	}
	return neg ? (long)-v : (long)v;
}

long long
strtoll(const char *s, char **end, int base)
{
	unsigned long long v;
	int neg, over;

	v = digits(s, end, base, (unsigned long long)LLONG_MAX + 1, &neg, &over);
	if(over || (!neg && v > LLONG_MAX)){
		errno = ERANGE;
		return neg ? LLONG_MIN : LLONG_MAX;
	}
	return neg ? (long long)-v : (long long)v;
}

unsigned long
strtoul(const char *s, char **end, int base)
{
	unsigned long long v;
	int neg, over;

	v = digits(s, end, base, ULONG_MAX, &neg, &over);
	if(over){
		errno = ERANGE;
		return ULONG_MAX;
	}
	return neg ? -v : v;
}

unsigned long long
strtoull(const char *s, char **end, int base)
{
	unsigned long long v;
	int neg, over;

	v = digits(s, end, base, ULLONG_MAX, &neg, &over);
	if(over){
		errno = ERANGE;
		return ULLONG_MAX;
	}
	return neg ? -v : v;
}

/* intmax_t is long long's width here: inttypes.h's are those */
intmax_t
strtoimax(const char *s, char **end, int base)
{
	return strtoll(s, end, base);
}

uintmax_t
strtoumax(const char *s, char **end, int base)
{
	return strtoull(s, end, base);
}

intmax_t
imaxabs(intmax_t v)
{
	return v < 0 ? -v : v;
}

imaxdiv_t
imaxdiv(intmax_t n, intmax_t d)
{
	imaxdiv_t r;

	r.quot = n / d;
	r.rem = n % d;
	return r;
}

long
atol(const char *s)
{
	return strtol(s, NULL, 10);
}

long long
atoll(const char *s)
{
	return strtoll(s, NULL, 10);
}

double
atof(const char *s)
{
	return strtod(s, NULL);
}

float
strtof(const char *s, char **end)
{
	return strtod(s, end);
}

/* cproc's long double is double, and stdlib.h makes its strtold strtod itself */
#if __SIZEOF_LONG_DOUBLE__ != 8
long double
strtold(const char *s, char **end)
{
	return strtod(s, end);
}
#endif

void*
calloc(size_t n, size_t size)
{
	void *p;

	if(size != 0 && n > (size_t)-1 / size){
		errno = ENOMEM;
		return NULL;
	}
	if((p = malloc(n * size)) == NULL){
		errno = ENOMEM;
		return NULL;
	}
	memset(p, 0, n * size);
	return p;
}

/*
 * random: Marsaglia's xorshift64*, seeded by srandom (1 if never); rand
 * is the same sequence. Not for secrets: /dev/random is.
 */
static unsigned long long	seed = 1;

void
srandom(unsigned s)
{
	seed = s != 0 ? s : 1;
	seed ^= seed << 32;
}

long
random(void)
{
	seed ^= seed >> 12;
	seed ^= seed << 25;
	seed ^= seed >> 27;
	return (seed * 0x2545F4914F6CDD1DULL) >> 33;
}

void
srand(unsigned s)
{
	srandom(s);
}

int
rand(void)
{
	return random();
}

void*
bsearch(const void *key, const void *base, size_t n, size_t size, int (*cmp)(const void*, const void*))
{
	const char *p;
	size_t lo, hi, mid;
	int c;

	lo = 0;
	hi = n;
	while(lo < hi){
		mid = lo + (hi - lo) / 2;
		p = (const char*)base + mid * size;
		if((c = cmp(key, p)) == 0)
			return (void*)p;
		if(c < 0)
			hi = mid;
		else
			lo = mid + 1;
	}
	return NULL;
}

int abs(int i) { return i < 0 ? -i : i; }
long labs(long i) { return i < 0 ? -i : i; }
long long llabs(long long i) { return i < 0 ? -i : i; }

div_t
div(int a, int b)
{
	div_t d;

	d.quot = a / b;
	d.rem = a % b;
	return d;
}

ldiv_t
ldiv(long a, long b)
{
	ldiv_t d;

	d.quot = a / b;
	d.rem = a % b;
	return d;
}

lldiv_t
lldiv(long long a, long long b)
{
	lldiv_t d;

	d.quot = a / b;
	d.rem = a % b;
	return d;
}

/*
 * UTF-8: a code point from at most n bytes (-1 for a bad or short
 * sequence, as C wants), and the bytes of one. Overlong forms, surrogates
 * and anything past U+10FFFF are bad.
 */
int
mbtowc(wchar_t *wc, const char *s, size_t n)
{
	const unsigned char *p;
	unsigned int c, min;
	int len, i;

	if(s == NULL)
		return 0;	/* no shift states */
	if(n == 0)
		return -1;
	p = (const unsigned char*)s;
	c = p[0];
	if(c < 0x80){
		if(wc != NULL)
			*wc = c;
		return c != 0;
	}
	if(c >= 0xc2 && c <= 0xdf){
		len = 2;
		c &= 0x1f;
		min = 0x80;
	}else if(c >= 0xe0 && c <= 0xef){
		len = 3;
		c &= 0x0f;
		min = 0x800;
	}else if(c >= 0xf0 && c <= 0xf4){
		len = 4;
		c &= 0x07;
		min = 0x10000;
	}else{
		errno = EILSEQ;
		return -1;
	}
	if(n < (size_t)len){
		errno = EILSEQ;
		return -1;
	}
	for(i = 1; i < len; i++){
		if((p[i] & 0xc0) != 0x80){
			errno = EILSEQ;
			return -1;
		}
		c = c << 6 | (p[i] & 0x3f);
	}
	if(c < min || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)){
		errno = EILSEQ;
		return -1;
	}
	if(wc != NULL)
		*wc = c;
	return len;
}

int
wctomb(char *s, wchar_t wc)
{
	unsigned int c;

	if(s == NULL)
		return 0;
	c = wc;
	if(c < 0x80){
		s[0] = c;
		return 1;
	}
	if(c < 0x800){
		s[0] = 0xc0 | c >> 6;
		s[1] = 0x80 | (c & 0x3f);
		return 2;
	}
	if(c >= 0xd800 && c <= 0xdfff){
		errno = EILSEQ;
		return -1;
	}
	if(c < 0x10000){
		s[0] = 0xe0 | c >> 12;
		s[1] = 0x80 | (c >> 6 & 0x3f);
		s[2] = 0x80 | (c & 0x3f);
		return 3;
	}
	if(c <= 0x10ffff){
		s[0] = 0xf0 | c >> 18;
		s[1] = 0x80 | (c >> 12 & 0x3f);
		s[2] = 0x80 | (c >> 6 & 0x3f);
		s[3] = 0x80 | (c & 0x3f);
		return 4;
	}
	errno = EILSEQ;
	return -1;
}

int
mblen(const char *s, size_t n)
{
	return mbtowc(NULL, s, n);
}

size_t
mbstowcs(wchar_t *ws, const char *s, size_t n)
{
	size_t i;
	wchar_t wc;
	int k;

	for(i = 0; ws == NULL || i < n; i++){
		if((k = mbtowc(&wc, s, MB_CUR_MAX)) < 0)
			return (size_t)-1;
		if(ws != NULL)
			ws[i] = wc;
		if(k == 0)
			return i;
		s += k;
	}
	return i;
}

size_t
wcstombs(char *s, const wchar_t *ws, size_t n)
{
	char buf[MB_CUR_MAX];
	size_t total;
	int k;

	total = 0;
	for(;; ws++){
		if(*ws == 0){
			if(s != NULL && total < n)
				s[total] = 0;
			return total;
		}
		if((k = wctomb(buf, *ws)) < 0)
			return (size_t)-1;
		if(s != NULL){
			if(total + k > n)
				return total;
			memcpy(s + total, buf, k);
		}
		total += k;
	}
}

size_t
mbrtowc(wchar_t *wc, const char *s, size_t n, mbstate_t *st)
{
	int k;

	(void)st;
	if(s == NULL)
		return 0;
	if((k = mbtowc(wc, s, n)) < 0)
		return (size_t)-1;
	return k;
}

size_t
wcrtomb(char *s, wchar_t wc, mbstate_t *st)
{
	int k;

	(void)st;
	if(s == NULL)
		return 1;
	if((k = wctomb(s, wc)) < 0)
		return (size_t)-1;
	return k;
}

int
mbsinit(const mbstate_t *st)
{
	(void)st;
	return 1;
}

size_t
wcslen(const wchar_t *s)
{
	const wchar_t *p;

	for(p = s; *p != 0; p++)
		;
	return p - s;
}

/* a code point's columns: 0 for a combining mark or control, 2 for the wide East Asian blocks */
int
wcwidth(wchar_t wc)
{
	if(wc == 0)
		return 0;
	if(wc < 0x20 || (wc >= 0x7f && wc < 0xa0))
		return -1;
	if((wc >= 0x300 && wc <= 0x36f) || (wc >= 0x200b && wc <= 0x200f))
		return 0;
	if((wc >= 0x1100 && wc <= 0x115f) || (wc >= 0x2e80 && wc <= 0xa4cf) || (wc >= 0xac00 && wc <= 0xd7a3) ||
	   (wc >= 0xf900 && wc <= 0xfaff) || (wc >= 0xfe30 && wc <= 0xfe4f) || (wc >= 0xff00 && wc <= 0xff60) ||
	   (wc >= 0xffe0 && wc <= 0xffe6) || (wc >= 0x1f300 && wc <= 0x1faff) || (wc >= 0x20000 && wc <= 0x3fffd))
		return 2;
	return 1;
}
