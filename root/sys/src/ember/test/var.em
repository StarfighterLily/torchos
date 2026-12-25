// var.em: variadic functions, as docs/ember.md says, and many arguments: some on the stack on both machines
#include <u.h>
#include <libc.h>
#include "check.h"

int
sum(int n, ...)
{
	va_list ap;
	int total = 0;

	va_start(ap, n);
	while(n--)
		total += va_arg(ap, int);
	va_end(ap);
	return total;
}

long
lsum(int n, ...)
{
	va_list ap;
	long total;

	total = 0;
	va_start(ap, n);
	while(n-- > 0)
		total += va_arg(ap, long);
	va_end(ap);
	return total;
}

byte*
nth(int n, ...)
{
	va_list ap;
	byte *s;

	va_start(ap, n);
	do
		s = va_arg(ap, byte*);
	while(n-- > 0);
	va_end(ap);
	return s;
}

long
ten(int a, long b, int c, long d, byte e, long f, int g, long h, short i, long j)
{
	return a + 2*b + 3*c + 4*d + 5*e + 6*f + 7*g + 8*h + 9*i + 10*j;
}

int
firstof(va_list ap)
{
	return va_arg(ap, int);
}

int
first(int n, ...)
{
	va_list ap;
	int v;

	va_start(ap, n);
	v = firstof(ap);
	va_end(ap);
	return v + n;
}

int
mixed(byte a, short b, ...)
{
	va_list ap;
	int c;

	va_start(ap, b);
	c = va_arg(ap, int);
	va_end(ap);
	return a + b + c;
}

int
say(byte *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vfprint(1, fmt, ap);
	va_end(ap);
	return n;
}

void
main()
{
	CHECK(sum(4, 1, 2, 3, 4) == 10);
	CHECK(sum(0) == 0);
	CHECK(sum(12, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12) == 78);
	CHECK(lsum(3, 1L << 40, -1L, 2L) == (1L << 40) + 1);
	CHECK(lsum(9, 1L, 2L, 3L, 4L, 5L, 6L, 7L, 8L, 1L << 33) == 36 + (1L << 33));
	CHECK(strcmp(nth(2, "a", "b", "c", "d"), "c") == 0);
	CHECK(ten(1, 2, 3, 4, 5, 6, 7, 8, 9, 10L << 32) == 285 + (100L << 32));
	CHECK(ten(-1, 0, 0, 0, 255, 0, 0, 0, -2, 0) == -1 + 5*255 - 18);
	CHECK(first(1, 41) == 42);
	CHECK(mixed(200, -3, 3) == 200);
	CHECK(say("var %s %d %lld\n", "say", 42, 1LL << 40) == 25);
	DONE("var");
}
