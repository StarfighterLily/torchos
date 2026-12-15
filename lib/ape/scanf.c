/*
 * scanf.c: C's scanf, from a FILE or a string (C11 7.21.6.2). Each
 * conversion reads the longest run of characters that begins a number of
 * its kind and gives that run to strtoull or strtod (dtoa.c's, so a
 * number read is the one printf wrote); a run that doesn't end as a whole
 * number, as "1e+", is a matching failure with the run consumed, since a
 * FILE can give back only one character, and C11's 7.21.6.2 says as much.
 * An input failure (the end of the input before a directive has read
 * anything of its own) returns EOF if nothing was assigned.
 * There are no wide conversions (%lc, %ls).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <stddef.h>
#include <ctype.h>
#include <errno.h>

enum {
	Nbuf	= 512,	/* the longest number read; one longer is a matching failure */
};

/* where the characters come from: a FILE, or a string */
typedef struct {
	FILE	*f;
	const unsigned char	*s;
	long	n;	/* characters consumed, for %n */
	int	eof;	/* the input has ended */
} Src;

static int
get(Src *in)
{
	int c;

	if(in->f != NULL)
		c = fgetc(in->f);
	else if(*in->s != 0)
		c = *in->s++;
	else
		c = EOF;
	if(c == EOF)
		in->eof = 1;
	else
		in->n++;
	return c;
}

static void
unget(Src *in, int c)
{
	if(c == EOF)
		return;
	in->n--;
	if(in->f != NULL)
		ungetc(c, in->f);
	else
		in->s--;
}

static void
skipspace(Src *in)
{
	int c;

	while((c = get(in)) != EOF && isspace(c))
		;
	unget(in, c);
}

/* a run kept for strtod or strtoull: at most width characters, and no more than fit */
typedef struct {
	char	b[Nbuf];
	int	n;
	int	width;
} Run;

static int
room(Run *r)
{
	return r->n < r->width && r->n < Nbuf - 1;
}

/* the next character if it is one of set (a case-blind match of letters), kept in r */
static int
take(Src *in, Run *r, const char *set)
{
	int c;

	if(!room(r))
		return 0;
	c = get(in);
	if(c == EOF || strchr(set, tolower(c)) == NULL || c == 0){
		unget(in, c);
		return 0;
	}
	r->b[r->n++] = c;
	return 1;
}

static int
digits(Src *in, Run *r, const char *set)
{
	int n;

	for(n = 0; take(in, r, set); n++)
		;
	return n;
}

/* the letters of word, case-blind, after the first: all of them, or how many there were */
static int
word(Src *in, Run *r, const char *word)
{
	int n;
	char one[2];

	one[1] = 0;
	for(n = 0; word[n] != 0; n++){
		one[0] = word[n];
		if(!take(in, r, one))
			break;
	}
	return n;
}

static const char dec[] = "0123456789";
static const char hex[] = "0123456789abcdef";

/* a floating-point number's characters, as strtod reads them: 1 if they make one */
static int
floatrun(Src *in, Run *r)
{
	const char *set;
	int n, exp;

	take(in, r, "+-");
	if(take(in, r, "i")){
		if(word(in, r, "nf") != 2)
			return 0;
		n = word(in, r, "inity");
		return n == 0 || n == 5 ? 1 : 0;
	}
	if(take(in, r, "n")){
		if(word(in, r, "an") != 2)
			return 0;
		if(take(in, r, "(")){
			while(take(in, r, "0123456789abcdefghijklmnopqrstuvwxyz_"))
				;
			return take(in, r, ")");
		}
		return 1;
	}
	set = dec;
	exp = 'e';
	n = 0;
	if(take(in, r, "0")){
		n = 1;
		if(take(in, r, "x")){
			set = hex;
			exp = 'p';
			n = 0;
		}
	}
	n += digits(in, r, set);
	if(take(in, r, "."))
		n += digits(in, r, set);
	if(n == 0)
		return 0;
	if(exp == 'e' ? take(in, r, "e") : take(in, r, "p")){
		take(in, r, "+-");
		if(digits(in, r, dec) == 0)
			return 0;
	}
	return 1;
}

/* an integer's characters in base (0: as C writes it, which then says what base it was) */
static int
intrun(Src *in, Run *r, int *base)
{
	const char *set;
	int n;

	take(in, r, "+-");
	n = 0;
	if((*base == 0 || *base == 16) && take(in, r, "0")){
		n = 1;
		if(take(in, r, "x")){
			*base = 16;
			n = 0;
		}else if(*base == 0)
			*base = 8;
	}
	if(*base == 0)
		*base = 10;
	switch(*base){
	case 8:
		set = "01234567";
		break;
	case 16:
		set = hex;
		break;
	default:
		set = dec;
		break;
	}
	n += digits(in, r, set);
	return n > 0;
}

enum {
	Lnone,
	Lhh,
	Lh,
	Ll,
	Lll,
	Lj,
	Lz,
	Lt,
	LL,
};

static void
storeint(void *p, int len, unsigned long long v)
{
	switch(len){
	case Lhh:
		*(char*)p = v;
		break;
	case Lh:
		*(short*)p = v;
		break;
	case Ll:
		*(long*)p = v;
		break;
	case Lll:
		*(long long*)p = v;
		break;
	case Lj:
		*(intmax_t*)p = v;
		break;
	case Lz:
		*(size_t*)p = v;
		break;
	case Lt:
		*(ptrdiff_t*)p = v;
		break;
	default:
		*(int*)p = v;
		break;
	}
}

/* a %[ set: the characters between the brackets, ] first being one of them; fmt is after the [ */
static const char*
scanset(const char *fmt, unsigned char in[256])
{
	int neg, i, lo;

	neg = 0;
	if(*fmt == '^'){
		neg = 1;
		fmt++;
	}
	memset(in, 0, 256);
	if(*fmt == ']')
		in[(unsigned char)*fmt++] = 1;
	for(; *fmt != 0 && *fmt != ']'; fmt++){
		if(fmt[1] == '-' && fmt[2] != ']' && fmt[2] != 0 && (unsigned char)fmt[2] >= (unsigned char)fmt[0]){
			for(lo = (unsigned char)fmt[0]; lo <= (unsigned char)fmt[2]; lo++)
				in[lo] = 1;
			fmt += 2;
		}else
			in[(unsigned char)*fmt] = 1;
	}
	if(neg)
		for(i = 0; i < 256; i++)
			in[i] = !in[i];
	return fmt;
}

static int
doscan(Src *in, const char *fmt, va_list arg)
{
	int nassign, suppress, width, len, c, base, verb;
	unsigned char set[256];
	unsigned long long v;
	char *end, *s;
	double d;
	void *p;
	Run r;

	nassign = 0;
	for(; *fmt != 0; fmt++){
		if(isspace((unsigned char)*fmt)){
			skipspace(in);
			continue;
		}
		if(*fmt != '%' || fmt[1] == '%'){
			if(*fmt == '%'){
				fmt++;
				skipspace(in);
			}
			c = get(in);
			if(c == EOF)
				goto input;
			if(c != (unsigned char)*fmt){
				unget(in, c);
				return nassign;
			}
			continue;
		}
		fmt++;
		suppress = 0;
		if(*fmt == '*'){
			suppress = 1;
			fmt++;
		}
		width = 0;
		while(isdigit((unsigned char)*fmt))
			width = width*10 + *fmt++ - '0';
		len = Lnone;
		switch(*fmt){
		case 'h':
			len = Lh;
			if(*++fmt == 'h'){
				len = Lhh;
				fmt++;
			}
			break;
		case 'l':
			len = Ll;
			if(*++fmt == 'l'){
				len = Lll;
				fmt++;
			}
			break;
		case 'j':
			len = Lj;
			fmt++;
			break;
		case 'z':
			len = Lz;
			fmt++;
			break;
		case 't':
			len = Lt;
			fmt++;
			break;
		case 'L':
			len = LL;
			fmt++;
			break;
		}
		verb = *fmt;
		if(verb == 0)
			return nassign;
		if(verb != 'c' && verb != '[' && verb != 'n')
			skipspace(in);
		switch(verb){
		case 'n':
			if(!suppress)
				storeint(va_arg(arg, void*), len, in->n);
			continue;
		case 'd': case 'i': case 'o': case 'u': case 'x': case 'X': case 'p':
			base = verb == 'd' || verb == 'u' ? 10 : verb == 'o' ? 8 : verb == 'i' ? 0 : 16;
			r.n = 0;
			r.width = width > 0 ? width : Nbuf;
			if(!intrun(in, &r, &base)){
				if(r.n == 0 && in->eof)
					goto input;
				return nassign;
			}
			r.b[r.n] = 0;
			/* signed ones saturate as strtoll does, as glibc's and musl's scanf do */
			if(verb == 'd' || verb == 'i')
				v = strtoll(r.b, &end, base);
			else
				v = strtoull(r.b, &end, base);
			if(!suppress){
				p = va_arg(arg, void*);
				if(verb == 'p')
					*(void**)p = (void*)(uintptr_t)v;
				else
					storeint(p, len, v);
				nassign++;
			}
			break;
		case 'a': case 'e': case 'f': case 'g': case 'A': case 'E': case 'F': case 'G':
			r.n = 0;
			r.width = width > 0 ? width : Nbuf;
			if(!floatrun(in, &r)){
				if(r.n == 0 && in->eof)
					goto input;
				return nassign;
			}
			r.b[r.n] = 0;
			if(!suppress){
				p = va_arg(arg, void*);
				if(len == Ll || len == LL){
					d = strtod(r.b, &end);
					if(len == LL)
						*(long double*)p = d;
					else
						*(double*)p = d;
				}else
					*(float*)p = strtof(r.b, &end);
				nassign++;
			}
			break;
		case 's':
			s = suppress ? NULL : va_arg(arg, char*);
			if(width == 0)
				width = -1;
			c = get(in);
			if(c == EOF)
				goto input;
			for(; c != EOF && !isspace(c) && width != 0; width--){
				if(s != NULL)
					*s++ = c;
				c = get(in);
			}
			unget(in, c);
			if(s != NULL){
				*s = 0;
				nassign++;
			}
			break;
		case 'c':
			s = suppress ? NULL : va_arg(arg, char*);
			if(width == 0)
				width = 1;
			/* all width of them, or the conversion fails */
			for(; width > 0; width--){
				if((c = get(in)) == EOF)
					goto input;
				if(s != NULL)
					*s++ = c;
			}
			if(s != NULL)
				nassign++;
			break;
		case '[':
			fmt = scanset(fmt + 1, set);
			if(*fmt == 0)
				return nassign;
			s = suppress ? NULL : va_arg(arg, char*);
			if(width == 0)
				width = -1;
			c = get(in);
			if(c == EOF)
				goto input;
			if(!set[c]){
				unget(in, c);
				return nassign;
			}
			for(; c != EOF && set[c] && width != 0; width--){
				if(s != NULL)
					*s++ = c;
				c = get(in);
			}
			unget(in, c);
			if(s != NULL){
				*s = 0;
				nassign++;
			}
			break;
		default:
			return nassign;
		}
	}
	return nassign;

	/*
	 * C11 says EOF only before the first conversion; glibc and musl say it
	 * when none was assigned, a suppressed one not counting, and ports
	 * looping till scanf gives EOF were written against them
	 */
input:
	return nassign == 0 ? EOF : nassign;
}

int
vfscanf(FILE *f, const char *fmt, va_list arg)
{
	Src in;

	memset(&in, 0, sizeof in);
	in.f = f;
	return doscan(&in, fmt, arg);
}

int
fscanf(FILE *f, const char *fmt, ...)
{
	va_list arg;
	int n;

	va_start(arg, fmt);
	n = vfscanf(f, fmt, arg);
	va_end(arg);
	return n;
}

int
vscanf(const char *fmt, va_list arg)
{
	return vfscanf(stdin, fmt, arg);
}

int
scanf(const char *fmt, ...)
{
	va_list arg;
	int n;

	va_start(arg, fmt);
	n = vfscanf(stdin, fmt, arg);
	va_end(arg);
	return n;
}

int
vsscanf(const char *s, const char *fmt, va_list arg)
{
	Src in;

	memset(&in, 0, sizeof in);
	in.s = (const unsigned char*)s;
	return doscan(&in, fmt, arg);
}

int
sscanf(const char *s, const char *fmt, ...)
{
	va_list arg;
	int n;

	va_start(arg, fmt);
	n = vsscanf(s, fmt, arg);
	va_end(arg);
	return n;
}
