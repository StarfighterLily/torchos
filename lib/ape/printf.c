/*
 * printf.c: C's printf, for files, strings and descriptors. The integer
 * verbs are done here; %e %f %g take their digits from David Gay's dtoa
 * (third_party/dtoa, design.md D17), which rounds correctly: mode 2 gives
 * so many significant digits (%e, %g), mode 3 so many after the point
 * (%f). %a is done from the bits. %n stores the count; there are no wide
 * strings.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include "sys9.h"

char*	dtoa(double, int, int, int*, int*, char**);
void	freedtoa(char*);

enum {
	Fminus	= 1<<0,
	Fplus	= 1<<1,
	Fspace	= 1<<2,
	Fsharp	= 1<<3,
	Fzero	= 1<<4,
	Fupper	= 1<<5,
};

/* where the output goes: a FILE, or a string of so many bytes */
typedef struct Out Out;
struct Out {
	FILE	*f;
	char	*s;
	size_t	n;
	size_t	len;	/* everything there would have been */
	int	err;
};

static void
put(Out *o, const char *p, size_t n)
{
	size_t k;

	if(n == 0)
		return;
	if(o->f != NULL){
		if(fwrite(p, 1, n, o->f) != n)
			o->err = 1;
	}else if(o->len + 1 < o->n){
		k = o->n - 1 - o->len;
		if(k > n)
			k = n;
		memcpy(o->s + o->len, p, k);
	}
	o->len += n;
}

static void
pad(Out *o, int c, int n)
{
	char b[32];
	int k;

	memset(b, c, sizeof b);
	for(; n > 0; n -= k){
		k = n < (int)sizeof b ? n : (int)sizeof b;
		put(o, b, k);
	}
}

/* prefix (a sign, 0x), zeros to make up a precision, the body, padded to the width */
static void
field(Out *o, int flags, int width, const char *pre, int zeros, const char *body, int nbody, const char *post, int npost)
{
	int npre, total;

	npre = strlen(pre);
	total = npre + zeros + nbody + npost;
	if(!(flags & Fminus) && !(flags & Fzero))
		pad(o, ' ', width - total);
	put(o, pre, npre);
	if(!(flags & Fminus) && (flags & Fzero))
		pad(o, '0', width - total);
	pad(o, '0', zeros);
	put(o, body, nbody);
	put(o, post, npost);
	if(flags & Fminus)
		pad(o, ' ', width - total);
}

static void
fmtint(Out *o, int flags, int width, int prec, int verb, uintmax_t v, int neg)
{
	char buf[72], *p, pre[4];
	const char *digits;
	int base, n, zeros;

	digits = verb == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
	base = 10;
	if(verb == 'o')
		base = 8;
	else if(verb == 'x' || verb == 'X' || verb == 'p')
		base = 16;
	p = buf + sizeof buf;
	while(v != 0){
		*--p = digits[v % base];
		v /= base;
	}
	n = buf + sizeof buf - p;
	pre[0] = 0;
	if(neg)
		strcpy(pre, "-");
	else if(flags & Fplus)
		strcpy(pre, "+");
	else if(flags & Fspace)
		strcpy(pre, " ");
	if(prec >= 0)
		flags &= ~Fzero;
	else
		prec = 1;
	zeros = prec > n ? prec - n : 0;
	if((flags & Fsharp) && base == 8 && zeros == 0 && (n == 0 || *p != '0'))
		zeros = 1;
	if(((flags & Fsharp) && base == 16 && n > 0) || verb == 'p')
		strcat(pre, verb == 'X' ? "0X" : "0x");
	field(o, flags, width, pre, zeros, p, n, "", 0);
}

static void
signof(char *pre, int neg, int flags)
{
	pre[0] = 0;
	if(neg)
		strcpy(pre, "-");
	else if(flags & Fplus)
		strcpy(pre, "+");
	else if(flags & Fspace)
		strcpy(pre, " ");
}

/* the exponent's text: a sign and at least two digits */
static int
fmtexp(char *buf, int c, int e)
{
	char *p;
	int n;

	p = buf;
	*p++ = c;
	*p++ = e < 0 ? '-' : '+';
	if(e < 0)
		e = -e;
	n = snprintf(p, 8, "%02d", e);
	return 2 + n;
}

static void
fmtfloat(Out *o, int flags, int width, int prec, int verb, double v)
{
	char *digits, *end, *body, pre[4], post[12];
	int decpt, neg, nd, sharp, mode, ndig, exp, style, n, i, k, npost;
	size_t need;

	if(prec < 0)
		prec = 6;
	sharp = flags & Fsharp;
	switch(verb){
	case 'e':
		mode = 2;
		ndig = prec + 1;
		break;
	case 'f':
		mode = 3;
		ndig = prec;
		break;
	default:	/* g */
		if(prec == 0)
			prec = 1;
		mode = 2;
		ndig = prec;
		break;
	}
	digits = dtoa(v, mode, ndig, &decpt, &neg, &end);
	if(digits == NULL){
		o->err = 1;
		return;
	}
	nd = end - digits;
	signof(pre, neg, flags);
	if(decpt == 9999){	/* Infinity or NaN */
		const char *s;
		if(digits[0] == 'I')
			s = (flags & Fupper) ? "INF" : "inf";
		else
			s = (flags & Fupper) ? "NAN" : "nan";
		freedtoa(digits);
		field(o, flags & ~Fzero, width, pre, 0, s, 3, "", 0);
		return;
	}
	if(nd == 0 || (nd == 1 && digits[0] == '0'))
		decpt = 1;	/* zero, or what rounded to it, has its one digit before the point */

	style = verb;
	if(verb == 'g'){
		exp = decpt - 1;
		if(exp < -4 || exp >= prec){
			style = 'e';
			prec = sharp ? prec - 1 : (nd > 1 ? nd - 1 : 0);
		}else{
			style = 'f';
			prec = sharp ? prec - 1 - exp : (nd - decpt > 0 ? nd - decpt : 0);
		}
	}

	/* body: the digits and the point, in a buffer of their own */
	if(style == 'e')
		need = prec + 3;
	else
		need = (decpt > 0 ? decpt : 1) + prec + 3;
	if((body = malloc(need)) == NULL){
		freedtoa(digits);
		o->err = 1;
		return;
	}
	n = 0;
	npost = 0;
	if(style == 'e'){
		body[n++] = nd > 0 ? digits[0] : '0';
		if(prec > 0 || sharp)
			body[n++] = '.';
		for(i = 1; i <= prec; i++)
			body[n++] = i < nd ? digits[i] : '0';
		exp = (nd == 0 || (nd == 1 && digits[0] == '0')) ? 0 : decpt - 1;
		npost = fmtexp(post, (flags & Fupper) ? 'E' : 'e', exp);
	}else{
		if(decpt <= 0)
			body[n++] = '0';
		else
			for(i = 0; i < decpt; i++)
				body[n++] = i < nd ? digits[i] : '0';
		if(prec > 0 || sharp)
			body[n++] = '.';
		for(k = 0; k < prec; k++){
			i = decpt + k;	/* the digit's index in digits */
			body[n++] = (i >= 0 && i < nd) ? digits[i] : '0';
		}
	}
	freedtoa(digits);
	field(o, flags, width, pre, 0, body, n, post, npost);
	free(body);
}

/* %a: 0x1.hhhp+e, from the bits; with a precision, rounded half to even */
static void
fmthex(Out *o, int flags, int width, int prec, double v)
{
	union { double d; uint64_t u; } u;
	char body[40], post[12], pre[6];
	const char *hex;
	uint64_t m, half, rest;
	int e, n, i, neg, lead, nd, npost;

	hex = (flags & Fupper) ? "0123456789ABCDEF" : "0123456789abcdef";
	u.d = v;
	neg = (u.u >> 63) != 0;
	e = (u.u >> 52) & 0x7ff;
	m = u.u & ((1ULL<<52) - 1);
	signof(pre, neg, flags);
	if(e == 0x7ff){
		field(o, flags & ~Fzero, width, pre, 0, m != 0 ? ((flags & Fupper) ? "NAN" : "nan") : ((flags & Fupper) ? "INF" : "inf"), 3, "", 0);
		return;
	}
	if(e == 0 && m == 0){
		lead = 0;
		e = 0;
	}else if(e == 0){
		lead = 0;
		e = -1022;
	}else{
		lead = 1;
		e -= 1023;
	}
	if(prec >= 0 && prec < 13){
		/* keep prec hex digits of the 13 */
		int drop = (13 - prec) * 4;
		half = 1ULL << (drop - 1);
		rest = m & ((1ULL << drop) - 1);
		m >>= drop;
		if(rest > half || (rest == half && (m & 1)))
			m++;
		if(m >> (prec * 4)){	/* carried into the leading digit */
			lead++;
			m &= (1ULL << (prec * 4)) - 1;
		}
		nd = prec;
	}else{
		nd = 13;
		while(nd > 0 && (m & 0xf) == 0){
			m >>= 4;
			nd--;
		}
	}
	strcat(pre, (flags & Fupper) ? "0X" : "0x");
	n = 0;
	body[n++] = '0' + lead;
	if(nd > 0 || (flags & Fsharp))
		body[n++] = '.';
	for(i = nd - 1; i >= 0; i--)
		body[n++] = hex[(m >> (4*i)) & 0xf];
	for(i = nd; i < prec; i++)
		body[n++] = '0';
	npost = fmtexp(post, (flags & Fupper) ? 'P' : 'p', e);
	/* %a's exponent has as few digits as it needs */
	if(post[2] == '0' && npost == 4){
		post[2] = post[3];
		npost = 3;
	}
	field(o, flags, width, pre, 0, body, n, post, npost);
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

static int
fmt(Out *o, const char *f, va_list arg)
{
	int flags, width, prec, len, c;
	uintmax_t u;
	intmax_t i;
	const char *s;
	char ch;
	double d;

	for(; *f != 0; f++){
		if(*f != '%'){
			s = f;
			while(f[1] != 0 && f[1] != '%')
				f++;
			put(o, s, f - s + 1);
			continue;
		}
		f++;
		flags = 0;
		for(;; f++){
			if(*f == '-')
				flags |= Fminus;
			else if(*f == '+')
				flags |= Fplus;
			else if(*f == ' ')
				flags |= Fspace;
			else if(*f == '#')
				flags |= Fsharp;
			else if(*f == '0')
				flags |= Fzero;
			else if(*f != '\'')
				break;
		}
		width = 0;
		if(*f == '*'){
			width = va_arg(arg, int);
			if(width < 0){
				flags |= Fminus;
				width = -width;
			}
			f++;
		}else
			while(*f >= '0' && *f <= '9')
				width = width*10 + *f++ - '0';
		prec = -1;
		if(*f == '.'){
			f++;
			prec = 0;
			if(*f == '*'){
				prec = va_arg(arg, int);
				f++;
			}else
				while(*f >= '0' && *f <= '9')
					prec = prec*10 + *f++ - '0';
		}
		if(flags & Fminus)
			flags &= ~Fzero;
		len = Lnone;
		switch(*f){
		case 'h':
			len = Lh;
			if(*++f == 'h'){
				len = Lhh;
				f++;
			}
			break;
		case 'l':
			len = Ll;
			if(*++f == 'l'){
				len = Lll;
				f++;
			}
			break;
		case 'q':
			len = Lll;
			f++;
			break;
		case 'j':
			len = Lj;
			f++;
			break;
		case 'z':
			len = Lz;
			f++;
			break;
		case 't':
			len = Lt;
			f++;
			break;
		case 'L':
			len = LL;
			f++;
			break;
		}
		c = *f;
		switch(c){
		case 0:
			return 0;
		case '%':
			put(o, "%", 1);
			break;
		case 'c':
			ch = va_arg(arg, int);
			field(o, flags & ~Fzero, width, "", 0, &ch, 1, "", 0);
			break;
		case 's':
			s = va_arg(arg, const char*);
			if(s == NULL)
				s = "(null)";
			field(o, flags & ~Fzero, width, "", 0, s, prec >= 0 ? (int)strnlen(s, prec) : (int)strlen(s), "", 0);
			break;
		case 'd':
		case 'i':
			switch(len){
			case Lhh: i = (signed char)va_arg(arg, int); break;
			case Lh: i = (short)va_arg(arg, int); break;
			case Ll: i = va_arg(arg, long); break;
			case Lll: i = va_arg(arg, long long); break;
			case Lj: i = va_arg(arg, intmax_t); break;
			case Lz: i = va_arg(arg, ssize_t); break;
			case Lt: i = va_arg(arg, ptrdiff_t); break;
			default: i = va_arg(arg, int); break;
			}
			fmtint(o, flags & ~Fsharp, width, prec, 'd', i < 0 ? -(uintmax_t)i : (uintmax_t)i, i < 0);
			break;
		case 'u':
		case 'o':
		case 'x':
		case 'X':
			switch(len){
			case Lhh: u = (unsigned char)va_arg(arg, unsigned); break;
			case Lh: u = (unsigned short)va_arg(arg, unsigned); break;
			case Ll: u = va_arg(arg, unsigned long); break;
			case Lll: u = va_arg(arg, unsigned long long); break;
			case Lj: u = va_arg(arg, uintmax_t); break;
			case Lz: u = va_arg(arg, size_t); break;
			case Lt: u = va_arg(arg, ptrdiff_t); break;
			default: u = va_arg(arg, unsigned); break;
			}
			fmtint(o, flags & ~(Fplus|Fspace), width, prec, c, u, 0);
			break;
		case 'p':
			u = (uintptr_t)va_arg(arg, void*);
			fmtint(o, flags & ~(Fplus|Fspace|Fsharp), width, prec, 'p', u, 0);
			break;
		case 'n':
			switch(len){
			case Lhh: *va_arg(arg, signed char*) = o->len; break;
			case Lh: *va_arg(arg, short*) = o->len; break;
			case Ll: *va_arg(arg, long*) = o->len; break;
			case Lll: *va_arg(arg, long long*) = o->len; break;
			case Lz: *va_arg(arg, size_t*) = o->len; break;
			default: *va_arg(arg, int*) = o->len; break;
			}
			break;
		case 'E':
		case 'F':
		case 'G':
		case 'A':
			flags |= Fupper;
			c += 'a' - 'A';
			/* fall through */
		case 'e':
		case 'f':
		case 'g':
		case 'a':
			if(len == LL)
				d = va_arg(arg, long double);
			else
				d = va_arg(arg, double);
			if(c == 'a')
				fmthex(o, flags, width, prec, d);
			else
				fmtfloat(o, flags, width, prec, c, d);
			break;
		default:	/* not a verb: printed as it was */
			put(o, "%", 1);
			put(o, f, 1);
			break;
		}
	}
	return 0;
}

int
vfprintf(FILE *f, const char *format, va_list arg)
{
	Out o;
	va_list a;

	memset(&o, 0, sizeof o);
	o.f = f;
	va_copy(a, arg);
	fmt(&o, format, a);
	va_end(a);
	if(o.err)
		return -1;
	return o.len;
}

int
vsnprintf(char *s, size_t n, const char *format, va_list arg)
{
	Out o;
	va_list a;

	memset(&o, 0, sizeof o);
	o.s = s;
	o.n = n;
	va_copy(a, arg);
	fmt(&o, format, a);
	va_end(a);
	if(n > 0)
		s[o.len < n ? o.len : n - 1] = 0;
	if(o.err){
		errno = ENOMEM;
		return -1;
	}
	return o.len;
}

int
vsprintf(char *s, const char *format, va_list arg)
{
	return vsnprintf(s, (size_t)-1 >> 1, format, arg);
}

int
vprintf(const char *format, va_list arg)
{
	return vfprintf(stdout, format, arg);
}

int
vdprintf(int fd, const char *format, va_list arg)
{
	char buf[1024], *p;
	va_list a;
	int n;

	va_copy(a, arg);
	n = vsnprintf(buf, sizeof buf, format, a);
	va_end(a);
	if(n < 0)
		return n;
	p = buf;
	if((size_t)n >= sizeof buf){
		if((p = malloc(n + 1)) == NULL)
			return _seterr(ENOMEM);
		va_copy(a, arg);
		vsnprintf(p, n + 1, format, a);
		va_end(a);
	}
	if(write(fd, p, n) != n)
		n = _syserr();
	if(p != buf)
		free(p);
	return n;
}

int
printf(const char *format, ...)
{
	va_list arg;
	int n;

	va_start(arg, format);
	n = vfprintf(stdout, format, arg);
	va_end(arg);
	return n;
}

int
fprintf(FILE *f, const char *format, ...)
{
	va_list arg;
	int n;

	va_start(arg, format);
	n = vfprintf(f, format, arg);
	va_end(arg);
	return n;
}

int
sprintf(char *s, const char *format, ...)
{
	va_list arg;
	int n;

	va_start(arg, format);
	n = vsprintf(s, format, arg);
	va_end(arg);
	return n;
}

int
snprintf(char *s, size_t size, const char *format, ...)
{
	va_list arg;
	int n;

	va_start(arg, format);
	n = vsnprintf(s, size, format, arg);
	va_end(arg);
	return n;
}

int
dprintf(int fd, const char *format, ...)
{
	va_list arg;
	int n;

	va_start(arg, format);
	n = vdprintf(fd, format, arg);
	va_end(arg);
	return n;
}
