// ops.em: every operator of docs/ember.md's list, with C's precedence, checked.
#include <u.h>
#include <libc.h>
#include "check.h"

int calls;

int
bump()
{
	calls = calls + 1;
	return calls;
}

void
main()
{
	int x = 10, y, i = 5, arr[5], *p = arr;
	byte b = 250, b2 = 255;
	long L = 0;
	sbyte sb = -128;

	CHECK(1 + 2 * 3 << 1 == 14);
	CHECK((1 | 2 ^ 3 & 4) == 3 && (6 & 3) == 2 && (6 | 3) == 7 && (6 ^ 3) == 5);
	CHECK((5 > 3) == 1 && (5 < 3) == 0 && 3 <= 3 && 4 >= 3 && 3 != 4 && !(3 == 4));
	CHECK(~0 == -1 && !5 == 0 && !0 == 1 && -(-3) == 3 && +4 == 4 && - -4 == 4);
	CHECK(10 - 2 - 3 == 5 && 100 / 10 / 2 == 5 && 17 % 5 * 2 == 4);
	CHECK((0 && bump()) == 0 && calls == 0);
	CHECK((1 || bump()) == 1 && calls == 0);
	CHECK((1 && bump()) == 1 && calls == 1);
	CHECK((0 || bump()) == 1 && calls == 2);
	CHECK((5 && 7) == 1 && (0 || 9) == 1 && (0 || 0) == 0);
	x += 5;
	CHECK(x == 15);
	x -= 3;
	CHECK(x == 12);
	x *= 2;
	CHECK(x == 24);
	x /= 5;
	CHECK(x == 4);
	x %= 3;
	CHECK(x == 1);
	x <<= 4;
	CHECK(x == 16);
	x >>= 2;
	CHECK(x == 4);
	x |= 3;
	CHECK(x == 7);
	x &= 5;
	CHECK(x == 5);
	x ^= 1;
	CHECK(x == 4);
	b += 10;
	CHECK(b == 4);
	p += 3;
	CHECK(p - arr == 3);
	p -= 1;
	CHECK(p - arr == 2);
	CHECK(i++ == 5 && i == 6 && ++i == 7 && i-- == 7 && --i == 5);
	b2++;
	CHECK(b2 == 0);
	CHECK(p++ == arr + 2 && p == arr + 3 && --p == arr + 2);
	L--;
	CHECK(L == -1);
	sb--;
	CHECK(sb == 127);
	CHECK((1 ? 2 : 3) == 2 && (0 ? 1 : 0 ? 2 : 3) == 3 && (p ? p : arr) == p);
	CHECK((x = 1, x + 1) == 2 && x == 1);
	x = y = 3;
	CHECK(x == 3 && y == 3);
	CHECK(-1 < 1 && (uint)-1 > 1 && &arr[1] > &arr[0] && arr < arr + 1);
	CHECK(sizeof(bump()) == 4 && calls == 2 && sizeof x == 4 && sizeof(arr) == 20 && sizeof arr[0] == 4);
	arr[0] = 3;
	arr[arr[0]] = 9;
	CHECK(arr[3] == 9 && 3[arr] == 9 && *(arr + 3) == 9);
	CHECK((x = 5) == 5 && (x += 2) == 7);
	// folded as AArch64 divides: the quotient wraps, the remainder is 0 (x86-64's idiv would trap in ec)
	CHECK((-2147483647-1) / -1 == -2147483647-1);
	CHECK((-2147483647-1) % -1 == 0);
	CHECK((-9223372036854775807L-1) / -1 == -9223372036854775807L-1);
	DONE("ops");
}
