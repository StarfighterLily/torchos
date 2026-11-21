#include <u.h>
#include <libc.h>

/*
 * count [n]: print 1 to n, a line each, with some arithmetic between
 * them so the CPU stays busy; with no n, forever. For the tests: a
 * process that is always ready to run (Flare's count).
 */

static volatile u64 sink;

void
main(int argc, char *argv[])
{
	long n, i;
	u64 x;
	int j;

	n = argc > 1 ? strtol(argv[1], nil, 10) : -1;
	x = 1;
	for(i = 1; n < 0 || i <= n; i++){
		for(j = 0; j < 100000; j++)
			x = x*6364136223846793005ULL + 1442695040888963407ULL;
		sink = x;
		print("%ld\n", i);
	}
	exits(nil);
}
