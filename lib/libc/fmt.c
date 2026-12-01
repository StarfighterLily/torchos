#include <u.h>
#include <libc.h>

/*
 * Formatted printing: the kernel's print (kernel/port/print.c) with %r,
 * and output that goes to a file descriptor as the buffer fills, so a
 * print is never cut short. snprint cuts at its buffer's end.
 */

typedef struct Fmt Fmt;
struct Fmt {
	char	*p;
	char	*e;		/* the buffer's last byte: kept for the 0 */
	char	*start;
	int	fd;		/* where it goes when full; Fstring for a string, Fgrow for smprint's */
	int	n;		/* bytes written out so far */
	int	failed;		/* a write of them was */
};

enum {
	Fstring	= -1,
	Fgrow	= -2,
};

enum {
	Fleft	= 1<<0,
	Fzero	= 1<<1,
	Falt	= 1<<2,
	Fsigned	= 1<<3,
	Fupper	= 1<<4,
};

/* smprint's buffer doubles; when memory runs out, start is nil and output stops */
static void
grow(Fmt *f)
{
	char *nb;
	usize have, used;

	if(f->start == nil)
		return;
	have = f->e - f->start + 1;
	used = f->p - f->start;
	if((nb = realloc(f->start, 2*have)) == nil){
		free(f->start);
		f->start = f->p = f->e = nil;
		return;
	}
	f->start = nb;
	f->p = nb + used;
	f->e = nb + 2*have - 1;
}

static void
flush(Fmt *f)
{
	if(f->fd == Fgrow){
		grow(f);
		return;
	}
	if(f->fd >= 0 && f->p > f->start){
		if(write(f->fd, f->start, f->p - f->start) != f->p - f->start)
			f->failed = 1;
		f->n += f->p - f->start;
		f->p = f->start;
	}
}

static void
put(Fmt *f, int c)
{
	if(f->p >= f->e)
		flush(f);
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
putnum(Fmt *f, u64 v, int base, int width, int prec, int flags)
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
	while(nd < prec && nd < (int)sizeof digits)
		digits[nd++] = '0';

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

static void
dofmt(Fmt *f, const char *fmt, va_list ap)
{
	char err[ERRMAX];
	const char *s;
	char c;
	int flags, width, prec, size, len;
	u64 v;

	for(; *fmt != 0; fmt++){
		if(*fmt != '%'){
			put(f, *fmt);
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
		size = 0;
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
			return;
		case '%':
			put(f, '%');
			break;
		case 'c':
			c = va_arg(ap, int);
			putstr(f, &c, 1, width, flags);
			break;
		case 'r':
			err[0] = 0;
			errstr(err, sizeof err);
			s = err;
			for(len = 0; s[len] != 0 && (prec < 0 || len < prec); len++)
				;
			putstr(f, s, len, width, flags);
			errstr(err, sizeof err);	/* swap it back: %r doesn't use it up */
			break;
		case 's':
			s = va_arg(ap, const char*);
			if(s == nil)
				s = "<nil>";
			for(len = 0; s[len] != 0 && (prec < 0 || len < prec); len++)
				;
			putstr(f, s, len, width, flags);
			break;
		case 'p':
			putnum(f, (uintptr)va_arg(ap, void*), 16, width, -1, flags | Falt);
			break;
		case 'd':
		case 'i':
			if(size >= 2)
				v = va_arg(ap, long long);
			else if(size == 1)
				v = va_arg(ap, long);
			else
				v = va_arg(ap, int);
			putnum(f, v, 10, width, prec, flags | Fsigned);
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
			putnum(f, v, *fmt == 'u' ? 10 : *fmt == 'o' ? 8 : 16, width, prec, flags);
			break;
		default:
			put(f, '%');
			put(f, *fmt);
			break;
		}
	}
}

int
vsnprint(char *buf, int n, const char *fmt, va_list ap)
{
	Fmt f;

	if(n <= 0)
		return 0;
	f.start = f.p = buf;
	f.e = buf + n - 1;
	f.fd = Fstring;
	f.n = 0;
	dofmt(&f, fmt, ap);
	*f.p = 0;
	return f.p - buf;
}

int
snprint(char *buf, int n, const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = vsnprint(buf, n, fmt, ap);
	va_end(ap);
	return r;
}

int
vfprint(int fd, const char *fmt, va_list ap)
{
	char buf[512];
	Fmt f;

	f.start = f.p = buf;
	f.e = buf + sizeof buf;
	f.fd = fd;
	f.n = 0;
	f.failed = 0;
	dofmt(&f, fmt, ap);
	flush(&f);
	return f.failed ? -1 : f.n;
}

int
fprint(int fd, const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = vfprint(fd, fmt, ap);
	va_end(ap);
	return r;
}

int
print(const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = vfprint(1, fmt, ap);
	va_end(ap);
	return r;
}

char*
vsmprint(const char *fmt, va_list ap)
{
	Fmt f;

	if((f.start = malloc(64)) == nil)
		return nil;
	f.p = f.start;
	f.e = f.start + 64 - 1;
	f.fd = Fgrow;
	f.n = 0;
	dofmt(&f, fmt, ap);
	if(f.start == nil)
		return nil;
	*f.p = 0;
	return f.start;
}

char*
smprint(const char *fmt, ...)
{
	va_list ap;
	char *s;

	va_start(ap, fmt);
	s = vsmprint(fmt, ap);
	va_end(ap);
	return s;
}
