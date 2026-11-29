/*
 * host.c: the host's side of tools/hostlib/libc.h.
 */
#include <u.h>
#include <libc.h>

static char err[ERRMAX];

void*
mallocz(usize n, int clr)
{
	return clr ? calloc(1, n) : malloc(n);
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

#ifndef snprint	/* prog.c has its own, with %r */
int
snprint(char *buf, int n, const char *fmt, ...)
{
	va_list a;
	int k;

	va_start(a, fmt);
	k = vsnprintf(buf, n, fmt, a);
	va_end(a);
	return k < n ? k : n-1;
}
#endif

void
werrstr(const char *fmt, ...)
{
	va_list a;

	va_start(a, fmt);
	vsnprintf(err, sizeof err, fmt, a);
	va_end(a);
}

int
errstr(char *buf, uint n)
{
	char tmp[ERRMAX];

	strecpy(tmp, tmp + sizeof tmp, err);
	strecpy(err, err + sizeof err, buf);
	strecpy(buf, buf + n, tmp);
	return 0;
}
