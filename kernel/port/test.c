#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * Kernel self-tests, chosen by test=NAME on the command line and run at
 * the end of main(). Each either returns (the machine then ends with
 * status 33) or deliberately brings the kernel down (status 35), and
 * tests/cases/ has a case for each that says which and compares the output.
 *
 * These exist for what can't be tested from a shell: the kernel's own
 * faults and panics. Once there are processes, tests are programs.
 */

/* volatile and noinline keep the compiler from seeing through the deliberate mistakes */
static volatile int zero;

static __attribute__((noinline)) void
nullwrite(void)
{
	volatile int *p;

	p = (volatile int*)(uintptr)zero;
	*p = 1;
}

static __attribute__((noinline)) int
divide(void)
{
	return 100 / zero;
}

static __attribute__((noinline)) void
fmt(void)
{
	char buf[16];
	int n;

	print("fmt: %d %5d|%-5d|%05d %u %x %#x %X %o\n", -42, 42, 42, 42, 4000000000u, 0xbeef, 0xbeef, 0xbeef, 8);
	print("fmt: %lld %llu %llx %ld %lu %zu\n", -(1LL<<40), 1ULL<<63, ~0ULL, -5L, 5UL, sizeof buf);
	print("fmt: %s|%8s|%-8s|%.2s|%c|%%|%s\n", "str", "right", "left", "cut", 'c', (char*)nil);
	n = snprint(buf, sizeof buf, "%s", "this is longer than sixteen bytes");
	print("fmt: %d \"%s\"\n", n, buf);
}

void
kerneltest(char *name)
{
	if(strcmp(name, "exit") == 0)
		return;
	if(strcmp(name, "fmt") == 0)
		fmt();
	else if(strcmp(name, "break") == 0){
		archbreak();
		print("back from the breakpoint\n");
	}else if(strcmp(name, "panic") == 0)
		panic("test %d", 1);
	else if(strcmp(name, "null") == 0)
		nullwrite();
	else if(strcmp(name, "divide") == 0)
		print("%d\n", divide());
	else if(strcmp(name, "illegal") == 0)
		archillegal();
	else
		panic("no test named %s", name);
}
