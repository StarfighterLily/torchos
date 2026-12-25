// withc.em: Ember and C calling each other as C calls C: structs of each size by value, bytes, pointers to
// functions; and libgfx's Rects. Built with withc.c's object: ec withc.em withc.o -l gfx
#include <u.h>
#include <libc.h>
#include <gfx.h>
#include "check.h"

struct big { long a, b, c; };

Rect cgrow(Rect, int);
Point cswap(Point);
byte cbyte(byte);
int ccall(int (*)(int), int);
struct big cbig(struct big);
int cfromem(void);
int cpass(void);
long clong(void);

int emdouble(int x) { return 2*x; }
byte emnext(byte b) { return b + 1; }
int embyte(byte b) { return b; }
long emlong(long a, int b, byte c) { return a + b + c; }
int triple(int x) { return 3*x; }

void
main()
{
	Rect r, g, i;
	Point p;
	struct big b = {1, 2, 3};

	r = rectat(1, 2, 10, 20);
	CHECK(r.x0 == 1 && r.y0 == 2 && r.x1 == 11 && r.y1 == 22);
	g = cgrow(r, 1);
	CHECK(g.x0 == 0 && g.y0 == 1 && g.x1 == 12 && g.y1 == 23);
	i = rectisect(r, rectat(5, 5, 100, 100));
	CHECK(i.x0 == 5 && i.y0 == 5 && i.x1 == 11 && i.y1 == 22);
	CHECK(recthas(r, 1, 2) && !recthas(r, 11, 2));
	p.x = 3;
	p.y = -4;
	p = cswap(p);
	CHECK(p.x == -4 && p.y == 3);

	CHECK(cbyte(199) == 200);
	CHECK(cbyte(255) == 0);
	CHECK(cfromem() == 200);
	CHECK(cpass() == 200);
	CHECK(clong() == (1L << 40) - 1 + 200);

	CHECK(ccall(triple, 5) == 25);
	b = cbig(b);
	CHECK(b.a == 2 && b.b == 4 && b.c == -3);

	DONE("withc");
}
