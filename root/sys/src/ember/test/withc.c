/* withc.c: C for withc.em to call, and that calls Ember back: cproc -c withc.c, then ec withc.em withc.o */
typedef struct Rect Rect;
typedef struct Point Point;

struct Rect { int x0, y0, x1, y1; };
struct Point { int x, y; };
struct big { long a, b, c; };

int emdouble(int);
unsigned char emnext(unsigned char);
int embyte(unsigned char);
long emlong(long, int, char);

Rect
cgrow(Rect r, int n)
{
	r.x0 -= n;
	r.y0 -= n;
	r.x1 += n;
	r.y1 += n;
	return r;
}

Point
cswap(Point p)
{
	Point q;

	q.x = p.y;
	q.y = p.x;
	return q;
}

/* char is signed in C on x86-64, unsigned on AArch64: 199 + 1 is 200's bits either way */
char
cbyte(char c)
{
	return c + 1;
}

int
ccall(int (*f)(int), int x)
{
	return f(x) + emdouble(x);
}

struct big
cbig(struct big b)
{
	b.a += 1;
	b.b *= 2;
	b.c = -b.c;
	return b;
}

int
cfromem(void)
{
	return emnext(199);
}

int
cpass(void)
{
	return embyte((char)200);
}

long
clong(void)
{
	return emlong(1L << 40, -1, (char)200);
}
