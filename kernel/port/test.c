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

/* the CPU's trap is what's tested here, not UBSan's report of the same thing */
static __attribute__((noinline, no_sanitize("undefined"))) int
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

/*
 * Every page the allocator has, taken in blocks of each order in turn and
 * marked at both ends with its own frame number; checked, and freed in the
 * order given (the allocator's own, or every other block and then the rest).
 * Returns how many pages it held, or -1 if a mark was wrong.
 */
static long
pagepattern(int mixed, int interleave)
{
	Page *list, *rest, *p, *next;
	u64 *v, pfn;
	long n;
	int order, bad;

	list = nil;
	n = 0;
	order = mixed ? Maxorder : 0;
	for(;;){
		p = pagealloc(order, Okernel);
		if(p == nil){
			if(order == 0)
				break;
			order--;
			continue;
		}
		pfn = p - pages;
		v = pageva(p);
		v[0] = pfn;
		v[(PGSIZE << order) / sizeof(u64) - 1] = ~pfn;
		p->next = list;
		list = p;
		n += 1L << order;
		if(mixed && order > 0)
			order--;
		else if(mixed)
			order = Maxorder;
	}
	bad = 0;
	for(p = list; p != nil; p = p->next){
		pfn = p - pages;
		v = pageva(p);
		if(v[0] != pfn || v[(PGSIZE << p->order) / sizeof(u64) - 1] != ~pfn)
			bad = 1;
	}
	rest = nil;
	for(p = list; p != nil; p = next){
		next = p->next;
		if(interleave && next != nil){
			/* keep the one after this for the second pass */
			list = next->next;
			next->next = rest;
			rest = next;
			next = list;
		}
		pagefree(p);
	}
	for(p = rest; p != nil; p = next){
		next = p->next;
		pagefree(p);
	}
	return bad ? -1 : n;
}

/* a checksum of the allocator's free lists: equal after two rounds means everything joined back the same */
static u64
freeshape(void)
{
	u64 h;

	h = pagesfree();
	for(int o = 0; o <= Maxorder; o++)
		h = h*1000003 + pagesfreeorder(o);
	return h;
}

static int
heaptest(void)
{
	enum { N = 600 };
	uchar **tab, *p;
	usize size;
	int i, ok;

	tab = malloc(N * sizeof *tab);
	if(tab == nil)
		return 0;
	ok = 1;
	for(i = 0; i < N; i++){
		size = 1 + (i * 37) % 9000;
		p = tab[i] = malloc(size);
		if(p == nil)
			return 0;
		for(usize j = 0; j < size; j++)
			if(p[j] != 0)
				ok = 0;		/* malloc promises zeros */
		memset(p, i, size);
	}
	for(i = 0; i < N; i++){
		size = 1 + (i * 37) % 9000;
		p = tab[i];
		if(p[0] != (uchar)i || p[size-1] != (uchar)i || p[size/2] != (uchar)i)
			ok = 0;
	}
	/* free the odd ones, then the even ones backwards */
	for(i = 1; i < N; i += 2)
		free(tab[i]);
	for(i = N-2; i >= 0; i -= 2)
		free(tab[i]);
	free(tab);
	return ok;
}

/* use all memory through fn (malloc, or stacks), chaining what's allocated through its first word; free it all */
static long
exhaust(int stacks)
{
	void **list, **p;
	long n;

	list = nil;
	for(n = 0;; n++){
		p = stacks ? stackalloc() : malloc(1024);
		if(p == nil)
			break;
		if(stacks)
			p--;		/* stackalloc returns the top: the word below it is the stack's first */
		*p = list;
		list = p;
	}
	while(list != nil){
		p = list;
		list = *p;
		if(stacks)
			stackfree(p + 1);
		else
			free(p);
	}
	return n;
}

static void
memtest(void)
{
	usize free0;
	u64 shape;
	long n, m;

	/*
	 * Stacks first, until a round leaves memory as the round before did:
	 * page tables for the vmap region are made on the way and kept, so
	 * the first round or two cost pages that don't come back.
	 */
	n = exhaust(1);
	shape = freeshape();
	for(int i = 0; i < 4; i++){
		m = exhaust(1);
		if(freeshape() == shape)
			break;
		shape = freeshape();
		m = -1;
	}
	free0 = pagesfree();
	print("torch: mem: %ld stacks, %lu pages free\n", n, free0);
	print("mem: every stack: %s\n", n > 0 && m > 0 ? "ok" : "bad");

	n = pagepattern(0, 0);
	print("mem: every page: %s\n", n == (long)free0 && pagesfree() == free0 ? "ok" : "bad");
	n = pagepattern(1, 0);
	print("mem: every size: %s\n", n == (long)free0 && freeshape() == shape ? "ok" : "bad");
	n = pagepattern(1, 1);
	print("mem: freed in another order: %s\n", n == (long)free0 && freeshape() == shape ? "ok" : "bad");
	n = pagepattern(0, 1);
	print("mem: and single pages: %s\n", n == (long)free0 && freeshape() == shape ? "ok" : "bad");
	print("mem: nothing left is nil: %s\n", pagealloc(Maxorder+1, Okernel) == nil ? "ok" : "bad");

	print("mem: heap: %s\n", heaptest() && freeshape() == shape ? "ok" : "bad");
	n = exhaust(0);
	print("torch: mem: %ld objects of 1 KB\n", n);
	print("mem: heap until there is none: %s\n", n > 0 && freeshape() == shape ? "ok" : "bad");
	m = exhaust(1);
	print("mem: stacks until there is none: %s\n", m > 0 && freeshape() == shape ? "ok" : "bad");
}

/* recursion with no end: the stack runs into its guard page */
static __attribute__((noinline)) int
deep(int n)
{
	volatile char pad[200];

	pad[0] = n;
	if(zero == 0)
		return deep(n + 1) + pad[0];
	return 0;
}

/*
 * Jump into memory that isn't text. UBSan's check of a function's type
 * reads the bytes before the function, which here may not be mapped at
 * all: the fault wanted is the jump's own.
 */
static __attribute__((noinline, no_sanitize("undefined"))) void
rundata(void)
{
	((void(*)(void))KADDR(kmesgpa))();
}

static void
ubsantest(void)
{
	static int tab[4];
	volatile int i, big, sink;

	/* each result is whatever the machine makes of it: reported, never printed or kept */
	i = 40;
	big = 0x7fffffff;
	sink = 1 << i;
	i = 4;
	sink = tab[i];
	sink = big + 1;
	USED(sink);
	print("ubsan: and the kernel carries on\n");
}

static void
lastlogtest(void)
{
	static char mark[] = "lastlog: none";
	char *s;
	usize n, len;

	s = lastlog(&n);
	if(s == nil){
		print("%s; restarting\n", mark);
		archreset();
	}
	len = strlen(mark);
	for(usize i = 0; i + len <= n; i++)
		if(memcmp(s + i, mark, len) == 0){
			print("lastlog: has what the boot before printed\n");
			return;
		}
	print("lastlog: %lu bytes, without the line looked for\n", n);
}

/* the real-time clock's next change of second, or 0 if three seconds pass without one */
static vlong
rtcedge(void)
{
	vlong s, t0;

	s = archrtc();
	t0 = nsec();
	while(archrtc() == s)
		if(nsec() - t0 > 3000000000LL)
			return 0;
	return s + 1;
}

/*
 * The clock against the real-time clock, which nothing of ours calibrated:
 * a second of the one must be a second of the other, and HZ ticks.
 */
static void
clocktest(void)
{
	vlong s, n0, n1, d, off;
	u64 t0, t1;

	if(rtcedge() == 0){
		print("clock: the real-time clock isn't running\n");
		return;
	}
	n0 = nsec();
	t0 = ticks;
	s = rtcedge();
	n1 = nsec();
	t1 = ticks;
	d = n1 - n0;
	off = n1 / 1000000000 - s;
	print("torch: clock: a second of the real-time clock took %lld ns and %llu ticks; the date is %lld s from it\n",
		d, t1 - t0, off);
	print("clock: a second is a second: %s\n", d > 950000000 && d < 1050000000 ? "ok" : "bad");
	/* an emulator on a busy host delivers late ticks as one, so fewer is allowed (86 seen); more never is */
	print("clock: and about %d ticks: %s\n", HZ, t1 - t0 >= HZ/2 && t1 - t0 <= HZ + 5 ? "ok" : "bad");
	print("clock: nsec is the date: %s\n", off >= -1 && off <= 1 ? "ok" : "bad");
}

static int
later(void *v)
{
	return ticks >= *(u64*)v;
}

/* waiting, halted, for interrupts: the tick must wake the CPU each time */
static void
idletest(void)
{
	u64 until;
	vlong t0, d;

	t0 = nsec();
	until = ticks + HZ/2;
	waitfor(later, &until);
	d = nsec() - t0;
	print("torch: idle: %d ticks took %lld ns\n", HZ/2, d);
	print("idle: half a second of ticks, asleep between them: %s\n", d > 400000000 && d < 1000000000 ? "ok" : "bad");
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
	else if(strcmp(name, "mem") == 0)
		memtest();
	else if(strcmp(name, "stack") == 0)
		print("%d\n", deep(0));
	else if(strcmp(name, "rotext") == 0)
		*(volatile char*)text = 0;		/* the kernel's text is read-only */
	else if(strcmp(name, "nxdata") == 0)
		rundata();				/* and nothing outside it can be run */
	else if(strcmp(name, "ubsan") == 0)
		ubsantest();
	else if(strcmp(name, "lastlog") == 0)
		lastlogtest();
	else if(strcmp(name, "clock") == 0)
		clocktest();
	else if(strcmp(name, "idle") == 0)
		idletest();
	else
		panic("no test named %s", name);
}
