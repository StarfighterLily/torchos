// decl.em: ec's declarations (docs/ember.md, "Declarations"), each value printed.
#include <u.h>
#include <libc.h>

int score;
int table[4] = { 1, 2, 4, 8 };
byte name[16] = "torch";
byte *words[] = { "one", "two", "three" };
int grid[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };
long big = 1099511627776;
const int W = 320 / 8;
int row[W];
enum { A, B = 5, C, D = B * 2 };
enum colour { Red, Green, Blue };
typedef int number;
typedef byte *string;
number nums[] = { 10, 20, 30, 40, 50 };
string greeting = "hello";
static int hidden = 7;
extern int later;
int *ptable = table;
int *pthird = &table[2];
byte *pname = name + 1;
static_assert(sizeof row == 160, "row");
static_assert(sizeof(int) == 4 && sizeof(long) == 8, "sizes");
_Static_assert(C == 6);
struct pair { byte b; long l; };
union either { byte b[3]; int i; };

int
counter()
{
	static int calls;
	calls = calls + 1;
	return calls;
}

void
main()
{
	int i = 3, *p = &i;
	const int N = 4;
	int a[N] = { 1, 2 };
	long sum = 0;
	byte local[8] = "abc";

	print("score = %d\n", score);
	print("table = %d %d %d %d\n", table[0], table[1], table[2], table[3]);
	print("name = %s, name[5] = %d, sizeof name = %d\n", name, name[5], (int)sizeof name);
	print("words = %s %s %s, %d of them\n", words[0], words[1], words[2], (int)(sizeof words / sizeof words[0]));
	print("grid[1][2] = %d, grid[0][1] = %d\n", grid[1][2], grid[0][1]);
	print("big = %lld\n", big);
	print("W = %d, sizeof row = %d\n", W, (int)sizeof row);
	print("A B C D = %d %d %d %d, Blue = %d\n", A, B, C, D, Blue);
	print("nums = %d of them, nums[4] = %d\n", (int)(sizeof nums / sizeof(number)), nums[4]);
	print("greeting = %s, hidden = %d, later = %d\n", greeting, hidden, later);
	print("ptable[3] = %d, *pthird = %d, pname = %s\n", ptable[3], *pthird, pname);
	print("i = %d, *p = %d\n", i, *p);
	*p = 9;
	print("now i = %d\n", i);
	print("a = %d %d %d %d\n", a[0], a[1], a[2], a[3]);
	print("local = %s, local[7] = %d\n", local, local[7]);
	sum = a[0] + a[1] + N;
	print("sum = %lld\n", sum);
	counter();
	counter();
	print("counter = %d\n", counter());
	print("sizeof struct pair = %d, union either = %d\n", (int)sizeof(struct pair), (int)sizeof(union either));
	print("sizes: %d %d %d %d %d %d %d %d %d\n", (int)sizeof(byte), (int)sizeof(sbyte), (int)sizeof(short),
		(int)sizeof(ushort), (int)sizeof(int), (int)sizeof(uint), (int)sizeof(long), (int)sizeof(ulong), (int)sizeof(void*));
	print("sizes: %d %d %d %d\n", (int)sizeof(char), (int)sizeof(unsigned long long), (int)sizeof(signed char), (int)sizeof(int (*)(int)));
}

int later = 11;
