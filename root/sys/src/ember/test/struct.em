// struct.em: structs, unions, bit-fields and pointers to functions, as docs/ember.md says
#include "check.h"

int print(byte *, ...);

struct point { int x, y; };

struct point
add(struct point a, struct point b)
{
	a.x += b.x;			// a is the caller's copy, not its variable
	a.y += b.y;
	return a;
}

struct point
make(int x, int y)
{
	struct point p;

	p.x = x;
	p.y = y;
	return p;
}

struct rect { struct point min, max; };	// 16 bytes: two registers

struct rect
grow(struct rect r, int n)
{
	r.min.x -= n;
	r.min.y -= n;
	r.max.x += n;
	r.max.y += n;
	return r;
}

struct three { long a, b, c; };		// 24 bytes: in memory

struct three
rotate(struct three t)
{
	long a;

	a = t.a;
	t.a = t.b;
	t.b = t.c;
	t.c = a;
	return t;
}

struct small { byte a; short b; };	// 4 bytes

struct small
bump(struct small s)
{
	s.a++;
	s.b--;
	return s;
}

union either {
	uint word;
	byte bytes[4];
};

struct cell {
	uint alive : 1;
	uint age : 6;
	int drift : 3;		// -4 to 3
};

struct units {
	byte a : 3;
	byte : 0;		// the next byte
	byte b : 2;
	ulong big : 40;
	int last;
};

struct named {
	byte *name;
	struct point at;
	int tags[3];
};

struct named table[] = {
	{"one", {1, 2}, {7}},
	{"two", {3}},
};

struct cell cells[2] = { {1, 5, -3}, {0, 63, 3} };

struct point origin = {10, 20};
int *originy = &origin.y;

int twice(int x) { return 2*x; }
int square(int x) { return x*x; }
int negate(int x) { return -x; }

int (*fns[])(int) = {twice, square, negate};

struct ops {
	int (*f)(int);
	struct point (*mk)(int, int);
};

void
main()
{
	struct point p, d, q;
	struct rect r, g;
	struct three t;
	struct small s;
	union either e;
	struct cell c;
	struct units u;
	struct named loc = {"three", {5}};
	struct point pts[3];
	struct point *pp;
	struct ops o;
	int (*fp)(int);
	int i;

	p.x = 1;
	p.y = 2;
	d = p;
	d.x = 2;
	d.y = 4;
	q = add(p, d);
	CHECK(q.x == 3 && q.y == 6);
	CHECK(p.x == 1 && p.y == 2);
	CHECK(make(1, 2).x == 1);
	CHECK(make(1, 2).y == 2);
	CHECK(add(make(1, 1), make(2, 3)).y == 4);
	q = p;
	CHECK(q.x == 1 && q.y == 2);
	CHECK(sizeof(struct point) == 8 && sizeof(struct rect) == 16 && sizeof(struct three) == 24);

	r.min = make(1, 2);
	r.max = make(3, 4);
	g = grow(r, 1);
	CHECK(g.min.x == 0 && g.min.y == 1 && g.max.x == 4 && g.max.y == 5);
	CHECK(r.min.x == 1 && r.max.y == 4);

	t.a = 1;
	t.b = 2;
	t.c = 3;
	t = rotate(rotate(t));
	CHECK(t.a == 3 && t.b == 1 && t.c == 2);

	s.a = 255;
	s.b = 0;
	s = bump(s);
	CHECK(s.a == 0 && s.b == -1);

	for(i = 0; i < 3; i++)
		pts[i] = make(i, 10*i);
	pp = &pts[1];
	CHECK(pp->x == 1 && pp->y == 10);
	pp++;
	CHECK((*pp).y == 20);
	CHECK(pts[2].x == 2);

	e.word = 0x04030201;
	CHECK(e.bytes[0] == 1 && e.bytes[3] == 4);
	e.bytes[1] = 0xff;
	CHECK(e.word == 0x0403ff01);
	CHECK(sizeof(union either) == 4);

	CHECK(sizeof(struct cell) == 4);
	c.alive = 1;
	c.age = 0;
	c.drift = -4;
	CHECK(c.alive == 1 && c.drift == -4);
	c.drift = 3;
	CHECK(c.drift == 3);
	c.age = 63;
	CHECK(c.age == 63 && c.alive == 1 && c.drift == 3);
	c.age++;
	CHECK(c.age == 0 && c.alive == 1 && c.drift == 3);
	c.drift = 4;			// cut to 3 bits: -4
	CHECK(c.drift == -4);
	CHECK((c.age = 65) == 1);
	c.alive += 1;
	CHECK(c.alive == 0 && c.age == 1);
	CHECK(cells[0].alive == 1 && cells[0].age == 5 && cells[0].drift == -3);
	CHECK(cells[1].alive == 0 && cells[1].age == 63 && cells[1].drift == 3);

	u.a = u.b = 0;
	u.b = 3;
	CHECK(((byte*)&u)[1] == 3);
	CHECK(__builtin_offsetof(struct units, last) == 8);	// big fits in the first ulong
	CHECK(sizeof(struct units) == 16);
	u.a = 7;
	u.b = 3;
	u.big = 0xFFFFFFFFFF;
	CHECK(u.a == 7 && u.b == 3 && u.big == 0xFFFFFFFFFF);
	u.big++;
	CHECK(u.big == 0 && u.b == 3);

	CHECK(table[0].at.y == 2 && table[0].tags[0] == 7 && table[0].tags[1] == 0);
	CHECK(table[1].at.x == 3 && table[1].at.y == 0 && table[1].name[1] == 'w');
	CHECK(loc.at.x == 5 && loc.at.y == 0 && loc.tags[2] == 0 && loc.name[0] == 't');
	CHECK(*originy == 20);
	CHECK(__builtin_offsetof(struct named, tags[2]) == 24);

	CHECK(fns[0](3) == 6 && fns[1](3) == 9 && fns[2](3) == -3);
	fp = square;
	CHECK((*fp)(5) == 25 && fp(4) == 16);
	o.f = negate;
	o.mk = make;
	CHECK(o.f(1) == -1 && o.mk(7, 8).y == 8);

	DONE("struct");
}
