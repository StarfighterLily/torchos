// types.em: Ember's numbers, conversions and pointers (docs/ember.md, "Types"), checked.
#include <u.h>
#include <libc.h>
#include "check.h"

void
main()
{
	byte b = 200;
	sbyte s = b;
	int i = b;
	long l = s, l2 = -1;
	uint ui = l2;
	ulong u = (uint)-1;
	int a[4], *p = &a[1], *q, *r, *ip = 0;
	long n = (long)p;
	void *v = p;
	byte *bp = (byte*)p;

	CHECK(sizeof(0x7fffffff) == 4 && 0x7fffffff > 0);
	CHECK(sizeof(0x80000000) == 4 && -1 < 0x80000000 == 0);
	CHECK(sizeof(3000000000) == 4 && 3000000000 > 0);
	CHECK(sizeof(4294967296) == 8);
	CHECK(sizeof(1u) == 4 && sizeof(1l) == 8 && sizeof(1ul) == 8 && sizeof(1ll) == 8 && sizeof(1ULL) == 8);
	CHECK(sizeof(0xffffffffffffffff) == 8 && 0xffffffffffffffff > 0);
	CHECK(sizeof(9223372036854775807) == 8 && 9223372036854775807 > 0);
	CHECK(0b101 == 5 && 0755 == 493 && 1_000_000 == 1000000 && 0xff_ff == 65535 && 0b1111_0000 == 240);
	CHECK('a' == 97 && '\n' == 10 && '\x1b' == 27 && '\377' == 255 && '\\' == 92 && '\'' == 39);
	CHECK(sizeof('a') == 4);
	CHECK((byte)200 > 0 && (byte)-1 == 255 && (sbyte)200 == -56);
	CHECK((short)70000 == 4464 && (ushort)-1 == 65535 && (int)4294967297 == 1 && (uint)-1 == 4294967295);
	CHECK(i == 200 && s == -56 && l == -56 && ui == 4294967295 && u == 4294967295);
	CHECK((char)255 == 255 && (char)-1 > 0);
	CHECK(-16 >> 2 == -4 && (uint)-16 >> 28 == 15 && (long)1 << 40 == 1099511627776);
	CHECK((uint)1 - 2 > 0 && (long)1 - (uint)2 < 0 && 1ul - 2 > 0);
	CHECK(-7 / 2 == -3 && -7 % 2 == -1 && (uint)-7 / 2 == 2147483644);
	CHECK(b + b == 400 && (byte)(b + b) == 144);
	CHECK(p - a == 1 && sizeof(p - a) == 8 && p - &a[3] == -2);
	q = n;
	r = v;
	CHECK(q == p && r == p && ip == 0 && p != 0);
	CHECK(bp + 4 == (byte*)(p + 1) && (long)(p + 1) - (long)p == 4);
	CHECK(min(3, -2) == -2 && max(3u, 4) == 4 && abs(-5) == 5 && max(-1, 2l) == 2);
	{
		int min = 7;
		CHECK(min == 7);
	}
	CHECK(min(1, 2) == 1);
	DONE("types");
}
