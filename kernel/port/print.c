#include "u.h"
#include "lib.h"
#include "port.h"

/*
 * Formatted printing. The verbs are listed in lib.h.
 * vsnprint always terminates buf and returns the number of bytes it wrote,
 * not counting the terminator: output that doesn't fit is cut, never overrun.
 */

typedef struct Fmt Fmt;
struct Fmt {
	char	*p;
	char	*e;	/* the last byte of the buffer, kept for the terminator */
};

enum {
	Fleft	= 1<<0,
	Fzero	= 1<<1,
	Falt	= 1<<2,
	Fsigned	= 1<<3,
	Fupper	= 1<<4,
};

static void
put(Fmt *f, int c)
{
	if(f->p < f->e)
		*f->p++ = c;
}

static void
pad(Fmt *f, int c, int n)
{
	while(n-- > 0)
		put(f, c);
}

static void
putstr(Fmt *f, const char *s, int len, int width, int flags)
{
	if(!(flags & Fleft))
		pad(f, ' ', width - len);
	for(int i = 0; i < len; i++)
		put(f, s[i]);
	if(flags & Fleft)
		pad(f, ' ', width - len);
}

static void
putnum(Fmt *f, u64 v, int base, int width, int flags)
{
	char digits[24], prefix[3];
	const char *set;
	int nd, np, neg, zeros;

	neg = 0;
	if((flags & Fsigned) && (s64)v < 0){
		neg = 1;
		v = -v;
	}
	set = (flags & Fupper) ? "0123456789ABCDEF" : "0123456789abcdef";
	nd = 0;
	do{
		digits[nd++] = set[v % base];
		v /= base;
	}while(v != 0);

	np = 0;
	if(neg)
		prefix[np++] = '-';
	if((flags & Falt) && base == 16){
		prefix[np++] = '0';
		prefix[np++] = (flags & Fupper) ? 'X' : 'x';
	}
	if((flags & Falt) && base == 8)
		prefix[np++] = '0';

	zeros = 0;
	if((flags & Fzero) && !(flags & Fleft))
		zeros = width - np - nd;
	if(zeros < 0)
		zeros = 0;
	if(!(flags & Fleft))
		pad(f, ' ', width - np - zeros - nd);
	for(int i = 0; i < np; i++)
		put(f, prefix[i]);
	pad(f, '0', zeros);
	for(int i = nd; i > 0; i--)
		put(f, digits[i-1]);
	if(flags & Fleft)
		pad(f, ' ', width - np - nd);
}

int
vsnprint(char *buf, usize n, const char *fmt, va_list ap)
{
	Fmt f;
	const char *s;
	char c;
	int flags, width, prec, size, len;
	u64 v;

	if(n == 0)
		return 0;
	f.p = buf;
	f.e = buf + n - 1;

	for(; *fmt != 0; fmt++){
		if(*fmt != '%'){
			put(&f, *fmt);
			continue;
		}
		fmt++;
		flags = 0;
		for(;; fmt++){
			if(*fmt == '-')
				flags |= Fleft;
			else if(*fmt == '0')
				flags |= Fzero;
			else if(*fmt == '#')
				flags |= Falt;
			else
				break;
		}
		width = 0;
		if(*fmt == '*'){
			width = va_arg(ap, int);
			if(width < 0){
				flags |= Fleft;
				width = -width;
			}
			fmt++;
		}else
			for(; *fmt >= '0' && *fmt <= '9'; fmt++)
				width = width*10 + *fmt - '0';
		prec = -1;
		if(*fmt == '.'){
			fmt++;
			prec = 0;
			if(*fmt == '*'){
				prec = va_arg(ap, int);
				fmt++;
			}else
				for(; *fmt >= '0' && *fmt <= '9'; fmt++)
					prec = prec*10 + *fmt - '0';
		}
		size = 0;		/* -2 hh, -1 h, 0 int, 1 l, 2 ll */
		for(;; fmt++){
			if(*fmt == 'l')
				size++;
			else if(*fmt == 'h')
				size--;
			else if(*fmt == 'z')
				size = 1;
			else
				break;
		}

		switch(*fmt){
		case 0:
			goto out;
		case '%':
			put(&f, '%');
			break;
		case 'c':
			c = va_arg(ap, int);
			putstr(&f, &c, 1, width, flags);
			break;
		case 's':
			s = va_arg(ap, const char*);
			if(s == nil)
				s = "<nil>";
			for(len = 0; s[len] != 0 && (prec < 0 || len < prec); len++)
				;
			putstr(&f, s, len, width, flags);
			break;
		case 'p':
			putnum(&f, (uintptr)va_arg(ap, void*), 16, width, flags | Falt);
			break;
		case 'd':
		case 'i':
			if(size >= 2)
				v = va_arg(ap, long long);
			else if(size == 1)
				v = va_arg(ap, long);
			else
				v = va_arg(ap, int);
			putnum(&f, v, 10, width, flags | Fsigned);
			break;
		case 'X':
			flags |= Fupper;
			/* fall through */
		case 'u':
		case 'x':
		case 'o':
			if(size >= 2)
				v = va_arg(ap, unsigned long long);
			else if(size == 1)
				v = va_arg(ap, unsigned long);
			else
				v = va_arg(ap, uint);
			putnum(&f, v, *fmt == 'u' ? 10 : *fmt == 'o' ? 8 : 16, width, flags);
			break;
		default:
			/* an unknown verb shows itself rather than vanishing */
			put(&f, '%');
			put(&f, *fmt);
			break;
		}
	}
out:
	*f.p = 0;
	return f.p - buf;
}

int
snprint(char *buf, usize n, const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = vsnprint(buf, n, fmt, ap);
	va_end(ap);
	return r;
}

int
print(const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprint(buf, sizeof buf, fmt, ap);
	va_end(ap);
	consputs(buf, n);
	return n;
}
