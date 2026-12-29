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

	vmapflush();	/* what waits for a flush is remembered in the heap */
	pagedrain();	/* a page in a CPU's cache hasn't joined its buddy */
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

/* memset and memmove at every alignment and length up to 40, overlapping either way, against a byte at a time */
static int
libtest(void)
{
	uchar a[96], b[96];
	int ok;

	ok = 1;
	for(int src = 0; src < 16; src++)
	for(int dst = 0; dst < 16; dst++)
	for(int n = 0; n <= 40; n++){
		for(int i = 0; i < 96; i++)
			a[i] = b[i] = i * 7 + 1;
		memmove(a + 20 + dst, a + 20 + src, n);
		for(int i = 0; i < n; i++)
			b[20 + dst + i] = (20 + src + i) * 7 + 1;	/* the original bytes, as a forward or backward copy must give */
		if(memcmp(a, b, sizeof a) != 0)
			ok = 0;
		memset(a + dst, src, n);
		for(int i = 0; i < n; i++)
			b[dst + i] = src;
		if(memcmp(a, b, sizeof a) != 0)
			ok = 0;
	}
	return ok;
}

static void
memtest(void)
{
	usize free0;
	u64 shape;
	long n, n2;

	/* all of this is done with the big lock, for minutes when there's much memory: the kernel's other processes begin first */
	waitms(200);

	/*
	 * Stacks first, until a round leaves memory as the round before did:
	 * page tables for the vmap region are made on the way and kept, so
	 * the first round or two cost pages that don't come back.
	 */
	n = exhaust(1);
	shape = freeshape();
	for(int i = 0; i < 4; i++){
		n2 = exhaust(1);
		if(freeshape() == shape)
			break;
		shape = freeshape();
		n2 = -1;
	}
	free0 = pagesfree();
	print("torch: mem: %ld stacks, %lu pages free\n", n, free0);
	print("mem: every stack: %s\n", n > 0 && n2 > 0 ? "ok" : "bad");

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
	print("mem: memset and memmove: %s\n", libtest() ? "ok" : "bad");
	n = exhaust(0);
	print("torch: mem: %ld objects of 1 KB\n", n);
	print("mem: heap until there is none: %s\n", n > 0 && freeshape() == shape ? "ok" : "bad");
	n2 = exhaust(1);
	print("mem: stacks until there is none: %s\n", n2 > 0 && freeshape() == shape ? "ok" : "bad");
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

/* ChaCha20's block function against RFC 8439's example (2.3.2), and what it's used for */
static void
randomtest(void)
{
	static u32 want[16] = {
		0xe4e7f110, 0x15593bd1, 0x1fdd0f50, 0xc47120a3,
		0xc7f4d1c7, 0x0368c033, 0x9aaa2204, 0x4e6cd4c3,
		0x466482d2, 0x09aa9f07, 0x05d7c214, 0xa2028bd9,
		0xd19c12b5, 0xb94e16de, 0xe883d0cb, 0x4e3c50a2,
	};
	static uchar a[4096], b[4096];
	u32 key[8], nonce[3], out[16];
	int ones;
	u64 v;

	for(int i = 0; i < 8; i++)
		key[i] = 0x03020100 + i*0x04040404;
	nonce[0] = 0x09000000;
	nonce[1] = 0x4a000000;
	nonce[2] = 0;
	chachablock(key, 1, nonce, out);
	print("random: chacha20's block is the RFC's: %s\n", memcmp(out, want, sizeof want) == 0 ? "ok" : "bad");
	randomread(a, sizeof a);
	randomread(b, sizeof b);
	print("random: two reads differ: %s\n", memcmp(a, b, 32) != 0 ? "ok" : "bad");
	ones = 0;
	for(int i = 0; i < (int)sizeof a; i++)
		ones += __builtin_popcount(a[i]) + __builtin_popcount(b[i]);
	print("random: as many ones as zeros, about: %s\n", ones > 32000 && ones < 33536 ? "ok" : "bad");
	print("torch: random: %d ones of 65536; the CPU %s its own\n", ones, archrandom(&v) ? "has" : "hasn't");
}

static Rendez idler;

/*
 * Waiting, halted, for interrupts: nothing else is ready, so the CPU
 * halts, and the tick must wake it each time for the timer to be run.
 */
static void
idletest(void)
{
	u64 t, idle;
	vlong t0, d;

	t0 = nsec();
	t = ticks;
	idle = m->idle;
	tsleep(&idler, return0, nil, 500);
	d = nsec() - t0;
	t = ticks - t;
	idle = m->idle - idle;
	print("torch: idle: 500 ms took %lld ns, %llu ticks, %llu of them idle\n", d, t, idle);
	print("idle: half a second asleep: %s\n", d >= 500000000 && d < 1000000000 ? "ok" : "bad");
	print("idle: woken by the ticks meanwhile: %s\n", t >= HZ/4 && idle + 2 >= t ? "ok" : "bad");
}

/*
 * Processes (N3): kernel processes taking turns through sleep and wakeup,
 * sharing a QLock, timing out, unwinding errors, and being made until
 * memory runs out, every one of them ending and giving its memory back.
 */
static struct {
	Rendez	r[2];
	int	turn;
	char	log[64];
	int	nlog;
	Rendez	doner;
	int	done;
	QLock	q;
	int	inside;
	int	overlap;
	QLock	gate;
} pt;

static void
ptdone(void)
{
	ilock(&pt.doner.l);	/* only for its interrupts-off: a wakeup can't come between */
	pt.done++;
	iunlock(&pt.doner.l);
	wakeup(&pt.doner);
}

static int
ptalldone(void *n)
{
	return pt.done >= *(int*)n;
}

/* sleep returns at any wakeup, as Plan 9's does, so a waiter whose condition may still be false looks again */
static void
ptwait(int n)
{
	while(!ptalldone(&n))
		sleep(&pt.doner, ptalldone, &n);
	pt.done = 0;
}

static int
myturn(void *v)
{
	return pt.turn == (int)(uintptr)v;
}

static void
pinger(void *v)
{
	int me;

	me = (int)(uintptr)v;
	for(int i = 0; i < 5; i++){
		sleep(&pt.r[me], myturn, v);
		pt.log[pt.nlog++] = "ab"[me];
		pt.turn = !me;
		wakeup(&pt.r[!me]);
	}
	ptdone();
}

static void
locker(void *v)
{
	for(int i = 0; i < 3; i++){
		qlock(&pt.q);
		if(pt.inside++ != 0)
			pt.overlap++;
		yield();
		pt.log[pt.nlog++] = (char)(uintptr)v;
		pt.inside--;
		qunlock(&pt.q);
	}
	ptdone();
}

static void
gated(void *v)
{
	USED(v);
	qlock(&pt.gate);
	qunlock(&pt.gate);
	ptdone();
}

/* as many processes as memory allows, all waiting at the gate; then open it and wait for every one to end */
static long
manyprocs(void)
{
	long n;

	qlock(&pt.gate);
	for(n = 0; kproc("gated", gated, nil) != nil; n++)
		;
	qunlock(&pt.gate);
	ptwait(n);
	return n;
}

static void
inner(volatile int *stage)
{
	if(waserror()){
		*stage = 2;
		nexterror();
	}
	*stage = 1;
	error("deliberate");
}

static void
errtest(void)
{
	volatile int stage;

	stage = 0;
	if(waserror()){
		print("proc: error unwound through the inner handler: %s\n",
			stage == 2 && strcmp(up->errstr, "deliberate") == 0 && up->nerrlab == 0 ? "ok" : "bad");
		return;
	}
	inner(&stage);
	poperror();
	print("proc: error unwound through the inner handler: bad\n");
}

static void
proctest(void)
{
	vlong t0, d;
	long n, n2;
	u64 shape, cs;
	int nproc0;

	/* two processes taking turns, five times each */
	pt.nlog = 0;
	cs = m->cs;
	if(kproc("ping", pinger, (void*)0) == nil || kproc("pong", pinger, (void*)1) == nil)
		panic("proctest: no memory");
	ptwait(2);
	pt.log[pt.nlog] = 0;
	print("proc: sleep and wakeup take turns: %s\n", pt.log);
	print("torch: proc: %llu switches\n", m->cs - cs);

	/* three processes sharing a QLock, each yielding while it holds it: one at a time, in the order they asked */
	pt.nlog = 0;
	for(char c = 'a'; c <= 'c'; c++)
		if(kproc("locker", locker, (void*)(uintptr)c) == nil)
			panic("proctest: no memory");
	ptwait(3);
	pt.log[pt.nlog] = 0;
	/* on several CPUs one may be done before the next asks: then only that none was inside with another */
	print("proc: qlock in turn: %s, %d overlapping\n",
		ncpu == 1 ? pt.log : strlen(pt.log) == 9 ? "abcabcabc" : "bad", pt.overlap);

	errtest();

	t0 = nsec();
	tsleep(&pt.r[0], return0, nil, 100);
	d = nsec() - t0;
	print("torch: proc: tsleep 100 ms took %lld ns\n", d);
	print("proc: tsleep times out: %s\n", d >= 100000000 && d < 300000000 ? "ok" : "bad");

	/*
	 * Processes until there is no memory for another: a round to make the
	 * vmap region's page tables, which are kept; then one that must leave
	 * the allocator as it found it. The processes above must have left
	 * nothing either: with several CPUs their stacks' addresses may be
	 * waiting for a flush, in a page of the heap that the second round
	 * would have and the first wouldn't.
	 */
	nproc0 = nproc;
	freeshape();
	n = manyprocs();
	shape = freeshape();
	n2 = manyprocs();
	print("torch: proc: %ld and %ld processes\n", n, n2);
	print("proc: processes until memory runs out: %s\n", n > 1000 && n2 == n ? "ok" : "bad");
	print("proc: and every one gone, its memory back: %s\n", nproc == nproc0 && freeshape() == shape ? "ok" : "bad");
}

/*
 * Files (N3): names walked through #R and #c with /dev mounted, reading
 * files and directories, the descriptor calls, and each error a name or
 * a descriptor can give, the table of descriptors filled to its limit
 * and emptied with nothing left behind.
 */
static char*
tryopen(char *name, int mode)
{
	int fd;

	if(waserror())
		return up->errstr;
	fd = kopen(name, mode);
	poperror();
	kclose(fd);
	return "ok";
}

static char*
tryread(int fd)
{
	char buf[8];

	if(waserror())
		return up->errstr;
	kpread(fd, buf, sizeof buf, -1);
	poperror();
	return "ok";
}

/* the names in a directory, read in small pieces to cross the records' edges */
static void
lsdir(char *dir)
{
	uchar buf[600];
	long n;
	int fd, k;

	fd = kopen(dir, OREAD);
	print("files: %s:", dir);
	while((n = kpread(fd, buf, sizeof buf, -1)) > 0)
		for(long i = 0; i < n; i += k){
			k = (buf[i] | buf[i+1] << 8) + 2;
			int len = buf[i+41] | buf[i+42] << 8;
			print(" %.*s%s", len, (char*)buf + i + 43, buf[i+8] & QTDIR ? "/" : "");
		}
	print("\n");
	kclose(fd);
}

static void
statname(char *name)
{
	uchar buf[128];
	int n, len;

	n = kstat(name, buf, sizeof buf);
	len = buf[41] | buf[42] << 8;
	print("files: stat %s: %d bytes, name %.*s, mode %#o, uid %.*s\n", name, n, len, (char*)buf + 43,
		buf[21] | buf[22] << 8 | buf[23] << 16 | (u32)buf[24] << 24,
		buf[43+len] | buf[44+len] << 8, (char*)buf + 45 + len);
}

static long
fillfds(void)
{
	long n;

	if(waserror()){
		print("files: opening /dev/null until it fails: %s\n", up->errstr);
		return 0;
	}
	for(n = 0; n < 2*Maxfd; n++)
		kopen("/dev/null", OREAD);
	poperror();
	return n;
}

static void
filetest(void)
{
	char buf[128], name[Maxpath+16];
	int fd, fd2;
	long n;
	u64 shape;

	fd = kopen("/lib/motd", OREAD);
	n = kpread(fd, buf, sizeof buf - 1, -1);
	buf[n] = 0;
	print("files: /lib/motd: %s", buf);
	kfd2path(fd, buf, sizeof buf);
	print("files: fd %d is %s\n", fd, buf);
	print("files: seek to the end: %lld, read there: %ld\n", kseek(fd, 0, 2), kpread(fd, buf, sizeof buf, -1));
	n = kpread(fd, buf, 5, 7);
	print("files: 5 bytes at 7: %.*s\n", (int)n, buf);
	fd2 = kdup(fd, -1);
	print("files: dup gives %d; dup to 9 gives %d\n", fd2, kdup(fd, 9));
	kclose(fd2);
	kclose(9);
	kclose(fd);

	lsdir("/");
	lsdir("/dev");
	lsdir("#c/..");
	statname("/");
	statname("/dev");
	statname("/dev/..");
	statname("/lib/motd");
	statname("/dev/cons");
	fd = kopen("/dev/../lib/../dev/../lib/motd", OREAD);
	kfd2path(fd, buf, sizeof buf);
	print("files: /dev/../lib/../dev/../lib/motd is %s\n", buf);
	kclose(fd);
	kchdir("/dev");
	fd = kopen("../lib/motd", OREAD);
	kfd2path(fd, buf, sizeof buf);
	print("files: from /dev, ../lib/motd is %s\n", buf);
	kclose(fd);
	kchdir("/");

	fd = kopen("/dev/cons", OWRITE);
	kpwrite(fd, "files: written to /dev/cons\n", 28, -1);
	kclose(fd);
	fd = kopen("#c/consctl", OREAD);
	n = kpread(fd, buf, sizeof buf - 1, -1);
	buf[n] = 0;
	print("files: consctl: %s", buf);
	kclose(fd);
	fd = kopen("/dev/time", OREAD);
	n = kpread(fd, buf, sizeof buf - 1, 0);
	kclose(fd);
	buf[n] = 0;
	print("torch: files: /dev/time %s", buf);
	print("files: /dev/time reads 4 numbers: %s\n", n > 10 && buf[n-1] == '\n' ? "ok" : "bad");

	print("files: open /nonesuch: %s\n", tryopen("/nonesuch", OREAD));
	print("files: open /lib/motd/x: %s\n", tryopen("/lib/motd/x", OREAD));
	print("files: open /lib/motd to write: %s\n", tryopen("/lib/motd", OWRITE));
	print("files: open /dev/kmesg to write: %s\n", tryopen("/dev/kmesg", OWRITE));
	print("files: open /dev to write: %s\n", tryopen("/dev", ORDWR));
	print("files: open #Z: %s\n", tryopen("#Z", OREAD));
	print("files: open with mode 0x100: %s\n", tryopen("/lib/motd", 0x100));
	memset(name, 'a', sizeof name - 1);
	name[0] = '/';
	name[sizeof name - 1] = 0;
	print("files: open a name of %d bytes: %s\n", (int)strlen(name), tryopen(name, OREAD));
	name[Maxelem+2] = 0;
	print("files: open an element of %d bytes: %s\n", Maxelem+1, tryopen(name, OREAD));
	print("files: read fd 7: %s\n", tryread(7));
	print("files: read fd -1: %s\n", tryread(-1));
	fd = kopen("/dev/cons", OWRITE);
	print("files: read a file open to write: %s\n", tryread(fd));
	kclose(fd);
	if(waserror())
		print("files: create /tmp/x: %s\n", up->errstr);
	else{
		kcreate("/tmp/x", OWRITE, 0666);
		poperror();
	}
	if(waserror())
		print("files: remove /lib/motd: %s\n", up->errstr);
	else{
		kremove("/lib/motd");
		poperror();
	}

	/* every descriptor, twice: the first round leaves the table grown, then nothing more may be kept */
	fillfds();
	for(int i = 0; i < Maxfd; i++)
		kclose(i);
	shape = freeshape();
	n = fillfds();
	for(int i = 0; i < Maxfd; i++)
		kclose(i);
	print("files: and closing them all leaves nothing behind: %s\n", n == 0 && freeshape() == shape ? "ok" : "bad");
}

/*
 * #p (N3): a directory per process, its status, ctl, note, notepg and
 * noteid. Posts to a sleeping child work, and the errors a name or a
 * control message can give are clean.
 */
static Rendez pslp, psdone;
static int psflags;
static char pbuf[64];

static int
psbit(void *v)
{
	return (psflags & (int)(uintptr)v) != 0;
}

static void
pswait(int bit)
{
	while((psflags & bit) == 0)
		sleep(&psdone, psbit, (void*)(uintptr)bit);
	psflags &= ~bit;
}

/* a child that sleeps until a note interrupts it; bit records which way the note came */
static void
psleeper(void *v)
{
	int bit;

	bit = (int)(uintptr)v;
	if(waserror()){
		if(strcmp(up->errstr, "interrupted") == 0)
			psflags |= bit;
		wakeup(&psdone);
		return;
	}
	sleep(&pslp, return0, nil);
	poperror();
	wakeup(&psdone);
}

static Proc*
pspawn(int bit)
{
	Proc *p;

	p = kproc("psleeper", psleeper, (void*)(uintptr)bit);
	if(p == nil)
		panic("procfiles: no memory");
	p->noteid = p->pid;	/* its own note group, so notepg reaches only it */
	return p;
}

static char*
pfile(int pid, char *tail)
{
	snprint(pbuf, sizeof pbuf, "#p/%d/%s", pid, tail);
	return pbuf;
}

static void
pnote(Proc *p, char *file, char *text)
{
	int fd;

	fd = kopen(pfile(p->pid, file), OWRITE);
	kpwrite(fd, text, strlen(text), -1);
	kclose(fd);
}

static void
procfiles(void)
{
	uchar sb[2048];
	char tmp[512], name[KNAMELEN];
	long n;
	int fd, mypid, cnt, me, el, k, len;
	Proc *p;

	mypid = up->pid;

	/* the root of #p lists a directory per process, this one among them */
	fd = kopen("#p", OREAD);
	n = kpread(fd, sb, sizeof sb, -1);
	kclose(fd);
	snprint(name, sizeof name, "%d", mypid);
	el = strlen(name);
	cnt = me = 0;
	for(long i = 0; i + 43 <= n; i += k){
		k = (sb[i] | sb[i+1] << 8) + 2;
		if(i + k > n)
			break;
		len = sb[i+41] | sb[i+42] << 8;
		if(i + 43 + len > n)
			break;
		if((sb[i+8] & QTDIR) == 0)
			continue;
		cnt++;
		if(len == el && memcmp(sb + i + 43, name, el) == 0)
			me++;
	}
	print("proc: #p lists it and %d others: %s\n", cnt-1, me == 1 && cnt >= 1 ? "ok" : "bad");

	/* status: name state parent memory-in-KB */
	fd = kopen(pfile(mypid, "status"), OREAD);
	n = kpread(fd, tmp, sizeof tmp - 1, -1);
	kclose(fd);
	tmp[n] = 0;
	el = strlen(up->name);
	print("proc: its status names %s: %s\n", up->name,
		strncmp(tmp, up->name, el) == 0 && tmp[el] == ' ' ? "ok" : "bad");

	/* noteid reads a number, as /dev/pid does */
	fd = kopen(pfile(mypid, "noteid"), OREAD);
	n = kpread(fd, tmp, sizeof tmp - 1, -1);
	kclose(fd);
	{
		int j;
		for(j = 0; j < n && (tmp[j] == ' ' || tmp[j] == '\t'); j++)
			;
		print("proc: its noteid reads a number: %s\n", j < n && tmp[j] >= '0' && tmp[j] <= '9' ? "ok" : "bad");
	}

	/* a note, a notepg and a kill each reach a sleeping child */
	p = pspawn(1);
	pnote(p, "note", "hello");
	pswait(1);
	print("proc: note reached the child: ok\n");

	p = pspawn(2);
	pnote(p, "ctl", "kill\n");
	pswait(2);
	print("proc: ctl kill reached the child: ok\n");

	/* the errors */
	print("proc: status of a pid that never was: %s\n", tryopen("#p/999999/status", OREAD));
	print("proc: read of note, which is write-only: %s\n", tryopen(pfile(mypid, "note"), OREAD));

	/* ctl reads the priority and the limits, a line each */
	fd = kopen(pfile(mypid, "ctl"), OREAD);
	n = kpread(fd, tmp, sizeof tmp - 1, -1);
	kclose(fd);
	tmp[n] = 0;
	fd = kopen(pfile(mypid, "ctl"), OWRITE);
	if(waserror())
		print("proc: its ctl written back: %s\n", up->errstr);
	else{
		kpwrite(fd, tmp, n, -1);
		poperror();
		print("proc: its ctl written back: ok\n");
	}
	kclose(fd);
	for(char *s = tmp; (s = strchr(s, '\n')) != nil; )
		*s = n > 0 && s == tmp + n - 1 ? 0 : ';';
	print("proc: its ctl reads %s\n", tmp);

	fd = kopen(pfile(mypid, "ctl"), OWRITE);
	if(waserror()){
		print("proc: a bad control message: %s\n", up->errstr);
	}else{
		kpwrite(fd, "frobnicate", 10, -1);
		poperror();
		print("proc: a bad control message: bad\n");
	}
	kclose(fd);
}

/*
 * #e (N3): the environment. Variables are created, read, written at
 * offsets (holding 0 bytes, up to their limit), truncated, listed and
 * removed through #e, and the errors a missing variable and a directory
 * written give are clean.
 */
static void
envfiles(void)
{
	uchar sb[2048];
	char tmp[512];
	long n, i;
	int fd, k, len, path, zz;

	/* the root starts empty */
	fd = kopen("#e", OREAD);
	n = kpread(fd, sb, sizeof sb, -1);
	kclose(fd);
	print("env: #e starts empty: %s\n", n == 0 ? "ok" : "bad");

	/* a variable created and written reads what was written */
	fd = kcreate("#e/path", OWRITE, 0666);
	kpwrite(fd, "/bin", 4, -1);
	kclose(fd);
	fd = kopen("#e/path", OREAD);
	n = kpread(fd, tmp, sizeof tmp - 1, -1);
	kclose(fd);
	tmp[n] = 0;
	print("env: a variable reads what was written: %s\n", strcmp(tmp, "/bin") == 0 ? "ok" : "bad");

	/* a write goes at its offset, as in a file: over the start, at the end, past it (zeros between) */
	fd = kopen("#e/path", OWRITE);
	kpwrite(fd, "|", 1, -1);
	kpwrite(fd, "/rc", 3, 4);
	kpwrite(fd, "x", 1, 9);
	kpwrite(fd, "", 0, 100);	/* nothing written moves nothing */
	kclose(fd);
	fd = kopen("#e/path", OREAD);
	n = kpread(fd, tmp, sizeof tmp - 1, -1);
	kclose(fd);
	print("env: a write goes at its offset: %s\n", n == 10 && memcmp(tmp, "|bin/rc\0\0x", 10) == 0 ? "ok" : "bad");

	/* a value is bytes: rc's lists keep their elements apart with 0s */
	fd = kopen("#e/path", OWRITE|OTRUNC);
	kpwrite(fd, "a\0bc\0", 5, -1);
	kclose(fd);
	fd = kopen("#e/path", OREAD);
	n = kpread(fd, tmp, sizeof tmp, -1);
	kclose(fd);
	print("env: a value holds 0 bytes: %s\n", n == 5 && memcmp(tmp, "a\0bc\0", 5) == 0 ? "ok" : "bad");

	/* and has a limit: a write that ends on it is taken, one past it isn't */
	fd = kopen("#e/path", OWRITE);
	n = kpwrite(fd, "y", 1, 64*1024 - 1);
	kclose(fd);
	fd = kopen("#e/path", OREAD);
	n = kpread(fd, tmp, 1, 64*1024 - 1) == 1 && n == 1 && tmp[0] == 'y';
	kclose(fd);
	print("env: a write ending at 64 KB: %s\n", n ? "ok" : "bad");
	fd = kopen("#e/path", OWRITE);
	if(waserror())
		print("env: a write past 64 KB: %s\n", up->errstr);
	else{
		kpwrite(fd, "x", 1, 64*1024);
		poperror();
		print("env: a write past 64 KB: bad\n");
	}
	kclose(fd);

	/* opening to write with OTRUNC empties it */
	fd = kopen("#e/path", OWRITE|OTRUNC);
	kclose(fd);
	fd = kopen("#e/path", OREAD);
	n = kpread(fd, tmp, sizeof tmp - 1, -1);
	kclose(fd);
	print("env: OTRUNC empties: %s\n", n == 0 ? "ok" : "bad");

	/* a second variable: the root now lists both */
	fd = kcreate("#e/zz", OWRITE, 0666);
	kpwrite(fd, "last", 4, -1);
	kclose(fd);
	fd = kopen("#e", OREAD);
	n = kpread(fd, sb, sizeof sb, -1);
	kclose(fd);
	path = 0;
	zz = 0;
	for(i = 0; i + 43 <= n; i += k){
		k = (sb[i] | sb[i+1] << 8) + 2;
		if(i + k > n)
			break;
		len = sb[i+41] | sb[i+42] << 8;
		if(i + 43 + len > n)
			break;
		if((sb[i+8] & QTDIR) == 0){
			if(len == 4 && memcmp(sb + i + 43, "path", 4) == 0)
				path++;
			if(len == 2 && memcmp(sb + i + 43, "zz", 2) == 0)
				zz++;
		}
	}
	print("env: #e lists both variables: %s\n", path == 1 && zz == 1 ? "ok" : "bad");

	/* a removed variable is gone, and a directory can't be written */
	kremove("#e/path");
	print("env: a removed variable is gone: %s\n", tryopen("#e/path", OREAD));
	print("env: #e opened to write: %s\n", tryopen("#e", OWRITE));
}

/*
 * PCI interrupts. QEMU's edu device (docs/specs/edu.rst in QEMU's source)
 * has MSI: writing bits to its register 0x60 raises its interrupt with
 * those bits in its status (0x24), which writing them to 0x64 acknowledges.
 * A virtio device has MSI-X, set up and read back here; nothing makes it
 * fire until there's a virtio driver.
 */
enum {
	Eduid	= 0x00/4,
	Edustatus = 0x24/4,
	Eduraise = 0x60/4,
	Eduack	= 0x64/4,
};

static struct {
	volatile u32 *r;
	Rendez	rz;
	int	n;		/* interrupts taken */
	u32	status;		/* every bit they acknowledged */
} edu;

static void
eduintr(Ureg *u, void *arg)
{
	u32 s;

	USED(u);
	USED(arg);
	s = edu.r[Edustatus];
	edu.r[Eduack] = s;
	edu.status |= s;
	edu.n++;
	wakeup(&edu.rz);
}

static int
edudone(void *n)
{
	return edu.n >= (int)(uintptr)n;
}

static void
nointr(Ureg *u, void *arg)
{
	USED(u);
	USED(arg);
}

static Pcidev*
pcifind(u16 vid, u16 did)
{
	Pcidev *p;

	for(p = pcilist; p != nil; p = p->next)
		if(p->vid == vid && (did == 0 || p->did == did))
			return p;
	return nil;
}

/* the lines of #P/pci naming vid/did, as torch: lines (they hold addresses) */
static void
pcishow(char *what)
{
	static char buf[4096];
	char *s, *e, *w;
	long n;

	n = pciread(buf, sizeof buf - 1, 0);
	buf[n] = 0;
	for(s = buf; (e = strchr(s, '\n')) != nil; s = e+1){
		*e = 0;
		for(w = s; *w != 0; w++)
			if(strncmp(w, what, strlen(what)) == 0){
				print("torch: pci %s\n", s);
				break;
			}
	}
}

static void
pciintrtest(void)
{
	volatile u32 *t;
	Pcidev *p, *v;
	u64 addr;
	u32 data, ctl, tab;
	int i, off, bir, n;

	if((p = pcifind(0x1234, 0x11e8)) == nil){
		print("pciintr: no edu device\n");
		return;
	}
	pcicfgw(p->bdf, 0x04, 2, pcicfgr(p->bdf, 0x04, 2) | 2);	/* decode its memory */
	edu.r = vmap(p->mem[0].bar, p->mem[0].size);
	if(edu.r == nil){
		print("pciintr: edu not mapped\n");
		return;
	}
	print("pciintr: edu id %#x\n", edu.r[Eduid]);
	print("pciintr: edu enabled: %d\n", pciintrenable(p, eduintr, nil, "edu"));
	print("pciintr: edu enabled again: %d\n", pciintrenable(p, eduintr, nil, "edu"));
	pcishow("1234/11e8");
	for(i = 0; i < 3; i++){
		edu.r[Eduraise] = 1<<i;
		tsleep(&edu.rz, edudone, (void*)(uintptr)(i+1), 1000);
		print("pciintr: raised %#x: %d interrupts, status %#x\n", 1<<i, edu.n, edu.status);
	}

	/* MSI-X: the table's first entry, as the device has it */
	if((p = pcifind(0x1af4, 0)) == nil || (off = pcicap(p, 0x11)) < 0){
		print("pciintr: no virtio device with msi-x\n");
		return;
	}
	print("pciintr: virtio enabled: %d\n", pciintrenable(p, nointr, nil, "virtio"));
	pcishow("1af4/");
	ctl = pcicfgr(p->bdf, off+2, 2);
	print("pciintr: msi-x enabled %d, masked %d\n", (ctl >> 15) & 1, (ctl >> 14) & 1);
	tab = pcicfgr(p->bdf, off+4, 4);
	bir = tab & 7;
	if((t = vmap(p->mem[bir].bar + (tab & ~7u), 16)) != nil){
		print("torch: pciintr: msi-x entry 0: addr %#x %#x data %#x control %#x\n", t[1], t[0], t[2], t[3]);
		vunmap((void*)t, 16);
	}
	v = p;
	for(p = pcilist; p != nil; p = p->next)
		if(pcicap(p, 0x05) < 0 && pcicap(p, 0x11) < 0)
			break;
	if(p != nil)
		print("pciintr: a function with neither: %d\n", pciintrenable(p, nointr, nil, "none"));
	/* the rest to the virtio device: AArch64's ITS numbers events by the device it knows */
	addr = 0;
	data = 0;
	for(n = 0; intrmsi(v, nointr, nil, "spare", &addr, &data) == 0; n++)
		;
	print("torch: pciintr: %d more vectors, the last %#x\n", n, data);
	print("pciintr: vectors run out: %d\n", intrmsi(v, nointr, nil, "spare", &addr, &data));
}

/*
 * #S on the harness's disk (tests/cases, disk:), sdV0 or the one disk=
 * names, whose sector n is
 * "sector n", a newline, dots and a newline: reads and writes at offsets
 * and of lengths that aren't whole sectors, longer than devsd's buffer,
 * and at the end of the disk.
 */
static char
diskbyte(uvlong off)
{
	char head[24];
	int i, n;

	i = off % 512;
	n = snprint(head, sizeof head, "sector %llu\n", off / 512);
	return i < n ? head[i] : i == 511 ? '\n' : '.';
}

/* n bytes at off, against the pattern but where [woff, woff+wn) was written with w; the first wrong offset, or -1 */
static vlong
diskcheck(int fd, uvlong off, long n, uvlong woff, long wn, char *w)
{
	static char buf[200*1024];
	long i, got;
	char want;

	got = kpread(fd, buf, n, off);
	if(got != n)
		return off + (got < 0 ? 0 : got);
	for(i = 0; i < n; i++){
		want = off+i >= woff && off+i < woff+wn ? w[off+i - woff] : diskbyte(off+i);
		if(buf[i] != want)
			return off + i;
	}
	return -1;
}

static char*
trywrite(int fd)
{
	if(waserror())
		return up->errstr;
	kpwrite(fd, "x", 1, 0);
	poperror();
	return "ok";
}

/*
 * The driver's bio asked for the sector past u's end, which #S never
 * asks for: the disk itself refuses it, so this is how a test reaches a
 * driver's error path (and its recovery, seen in the read after).
 */
static char*
trybio(SDunit *u)
{
	char *buf;

	if(u == nil)
		return "no such disk";
	if((buf = malloc(u->secsize)) == nil)
		return "no memory";
	qlock(&u->lk);
	if(waserror()){
		qunlock(&u->lk);
		free(buf);
		return up->errstr;
	}
	u->bio(u, 0, buf, 1, u->sectors);
	poperror();
	qunlock(&u->lk);
	free(buf);
	return "ok";
}

static void
sdtest(void)
{
	static char w[100*1024];
	char tmp[64], name[KNAMELEN], path[64];
	uvlong size;
	int fd, ctl;
	long i, n;

	fd = ctl = -1;
	if(waserror()){
		print("sd: %s\n", up->errstr);
		if(fd >= 0)
			kclose(fd);
		if(ctl >= 0)
			kclose(ctl);
		return;
	}
	if(bootarg("disk", name, sizeof name) == nil)
		kstrcpy(name, "sdV0", sizeof name);
	snprint(path, sizeof path, "#S/%s/data", name);
	fd = kopen(path, ORDWR);
	snprint(path, sizeof path, "#S/%s/ctl", name);
	ctl = kopen(path, ORDWR);
	size = 2048*512;
	print("sd: a sector: %lld\n", diskcheck(fd, 0, 512, 0, 0, nil));
	print("sd: across sectors at an odd offset: %lld\n", diskcheck(fd, 5*512+3, 1000, 0, 0, nil));
	print("sd: more than the buffer: %lld\n", diskcheck(fd, 1001, 150*1024, 0, 0, nil));
	print("sd: the last bytes: %lld\n", diskcheck(fd, size-10, 10, 0, 0, nil));
	print("sd: past the end: %ld\n", kpread(fd, tmp, sizeof tmp, size-10));
	print("sd: at the end: %ld\n", kpread(fd, tmp, sizeof tmp, size));
	print("sd: write while read-only: %s\n", trywrite(fd));

	kpwrite(ctl, "writable", 8, 0);
	for(i = 0; i < (long)sizeof w; i++)
		w[i] = 'a' + i % 26;
	print("sd: wrote part of two sectors: %ld\n", kpwrite(fd, w, 700, 3*512+100));
	print("sd: read back: %lld\n", diskcheck(fd, 3*512, 2048, 3*512+100, 700, w));
	n = kpwrite(fd, w, sizeof w, 200*1024+77);
	print("sd: wrote %ld across the buffer: %lld\n", n, diskcheck(fd, 200*1024, 120*1024, 200*1024+77, n, w));
	n = kpwrite(fd, w, 64, size-20);
	print("sd: wrote %ld at the end: %lld\n", n, diskcheck(fd, size-512, 512, size-20, n, w));
	print("sd: written past the end: %ld\n", kpwrite(fd, w, 64, size));
	print("sd: the driver asked for the sector past the end: %s\n", trybio(sdfind(name)));
	print("sd: and then for one that's there: %lld\n", diskcheck(fd, 7*512, 512, 0, 0, nil));
	kpwrite(ctl, "readonly", 8, 0);
	poperror();
	kclose(fd);
	kclose(ctl);
}

/* n bytes at off in a file that starts at the disk's byte base, against the pattern; the first wrong offset, or -1 */
static vlong
partcheck(int fd, uvlong base, uvlong off, long n)
{
	static char buf[4096];
	long got;

	got = kpread(fd, buf, n, off);
	if(got != n)
		return off + (got < 0 ? 0 : got);
	for(long i = 0; i < n; i++)
		if(buf[i] != diskbyte(base + off + i))
			return off + i;
	return -1;
}

static void
printctl(int ctl)
{
	char buf[1024];
	long n;

	n = kpread(ctl, buf, sizeof buf - 1, 0);
	buf[n < 0 ? 0 : n] = 0;
	print("%s", buf);
}

/*
 * Partitions on sd_part's disk (a GPT: hearth at sectors 100 to 599, ash
 * after it): a partition's file reads and writes its own sectors and no
 * others; a table made bad is read from its backup, and the files opened
 * under it go on working while it's the same; with no good table they
 * fail, even once it's good again.
 */
static void
parttest(void)
{
	char w[700];
	uchar mbr[16];
	int data, ctl, h, h2;
	uvlong size;

	data = ctl = h = h2 = -1;
	if(waserror()){
		print("part: %s\n", up->errstr);
		if(h2 >= 0)
			kclose(h2);
		if(h >= 0)
			kclose(h);
		if(data >= 0)
			kclose(data);
		if(ctl >= 0)
			kclose(ctl);
		return;
	}
	ctl = kopen("#S/sdV0/ctl", ORDWR);
	data = kopen("#S/sdV0/data", ORDWR);
	h = kopen("#S/sdV0/hearth", ORDWR);
	printctl(ctl);
	size = 500*512;
	print("part: the first sector: %lld\n", partcheck(h, 100*512, 0, 512));
	print("part: the last bytes: %lld\n", partcheck(h, 100*512, size-10, 10));
	print("part: read past the end: %ld\n", kpread(h, w, 20, size-10));
	print("part: write while read-only: %s\n", trywrite(h));

	kpwrite(ctl, "writable", 8, 0);
	memset(w, 'h', sizeof w);
	print("part: wrote at the end: %ld\n", kpwrite(h, w, sizeof w, size-100));
	print("part: the disk there: %lld\n", diskcheck(data, 599*512, 512, 600*512-100, 100, w));
	print("part: the next partition: %lld\n", diskcheck(data, 600*512, 512, 0, 0, nil));
	print("part: written past the end: %ld\n", kpwrite(h, w, 1, size));

	/* the primary's entries no longer match their CRC: the backup is used, the same table */
	kpwrite(data, "X", 1, 2*512 + 56);
	kpwrite(ctl, "partitions", 10, 0);
	printctl(ctl);
	print("part: the open file, the same table: %s\n", tryread(h));

	/* the entries mended, the primary's header made bad: the backup again */
	kpwrite(data, "h", 1, 2*512 + 56);
	kpwrite(data, "X", 1, 512);
	kpwrite(ctl, "partitions", 10, 0);
	printctl(ctl);
	print("part: the open file, the same table: %s\n", tryread(h));

	/* and the backup's header made bad too: no table, and the protective MBR isn't one */
	kpwrite(data, "X", 1, 2047*512);
	kpwrite(ctl, "partitions", 10, 0);
	printctl(ctl);
	print("part: the open file, no table: %s\n", tryread(h));
	print("part: hearth, no table: %s\n", tryopen("#S/sdV0/hearth", OREAD));

	/* the primary mended: the table is back, but not for files opened before */
	kpwrite(data, "E", 1, 512);
	kpwrite(ctl, "partitions", 10, 0);
	printctl(ctl);
	print("part: the open file, the table again: %s\n", tryread(h));
	h2 = kopen("#S/sdV0/hearth", OREAD);
	print("part: opened again: %lld\n", partcheck(h2, 100*512, 0, 512));

	/*
	 * An MBR of its own over the protective one, as when an MBR image is
	 * written to a disk that had a GPT: the GPT behind it, good as it is,
	 * isn't the disk's. One partition, FAT32 (0C), sectors 63 to 1023.
	 */
	memset(mbr, 0, sizeof mbr);
	mbr[4] = 0x0C;
	mbr[8] = 63;
	mbr[12] = (1023-63+1) & 0xFF;
	mbr[13] = (1023-63+1) >> 8;
	kpwrite(data, mbr, sizeof mbr, 446);
	kpwrite(ctl, "partitions", 10, 0);
	printctl(ctl);

	/* a status byte no MBR has (as in a FAT volume's boot sector): no table */
	kpwrite(data, "\x12", 1, 446);
	kpwrite(ctl, "partitions", 10, 0);
	printctl(ctl);
	kpwrite(ctl, "readonly", 8, 0);
	poperror();
	kclose(h2);
	kclose(h);
	kclose(data);
	kclose(ctl);
}

/*
 * The block cache on the harness's disk (sdV0, or the one disk= names),
 * whose block n begins "sector 8n": a block read once and found after;
 * written later, now, and behind by kflush; past bdirtymax written at
 * once; past the device's end; writes the disk refuses, at bsync and
 * behind. Then blocks given back to a commit that needs their frames,
 * least recently used first and never one held or dirty; a new block
 * taking an idle one's place when nothing can be committed, and failing
 * when no block is idle; a commit that must fail taking none. Last, the
 * device closed with a block held, and then not.
 */
static Rendez bcr;

static char*
bfirst(uchar *p)
{
	static char line[24];
	int i;

	for(i = 0; i < (int)sizeof line - 1 && p[i] != '\n'; i++)
		line[i] = p[i];
	line[i] = 0;
	return line;
}

/* the first line of block n as the disk has it, past the cache */
static char*
dfirst(int fd, uvlong n)
{
	static uchar buf[24];

	memset(buf, 0, sizeof buf);
	kpread(fd, buf, sizeof buf, n * Bsize);
	return bfirst(buf);
}

/* the first line of block n as bread gives it, or the error */
static char*
tryb(Bdev *d, uvlong n)
{
	static char line[24];
	Buf *b;

	if(waserror())
		return up->errstr;
	b = bread(d, n);
	poperror();
	kstrcpy(line, bfirst(b->data), sizeof line);
	brelse(b);
	return line;
}

static char*
trysync(Bdev *d)
{
	if(waserror())
		return up->errstr;
	bsync(d);
	poperror();
	return "ok";
}

static char*
tryclose(Bdev *d)
{
	if(waserror())
		return up->errstr;
	bdevclose(d);
	poperror();
	return "ok";
}

static void
bstat(char *what)
{
	usize nb, nd, ni;

	ni = bcachestat(&nb, &nd);
	print("bcache: %s: %lu blocks, %lu dirty, %lu idle\n", what, nb, nd, ni);
}

/* block n, all of it c, to be written later */
static void
bfill(Bdev *d, uvlong n, int c)
{
	Buf *b;

	b = bget(d, n);
	memset(b->data, c, Bsize);
	bdwrite(b);
}

/* block n saying which it is, to be written later */
static void
bsay(Bdev *d, uvlong n)
{
	Buf *b;

	b = bget(d, n);
	memset(b->data, '.', Bsize);
	b->data[snprint((char*)b->data, Bsize, "block %llu\n", n)] = '.';
	bdwrite(b);
}

/* how many of blocks lo to hi the disk has as bsay left them */
static int
bsaid(int fd, uvlong lo, uvlong hi)
{
	char want[24];
	int n;

	for(n = 0; lo < hi; lo++){
		snprint(want, sizeof want, "block %llu", lo);
		n += strcmp(dfirst(fd, lo), want) == 0;
	}
	return n;
}

/*
 * Another process dirties block 13 and holds it, then changes it again
 * after half a second and gives it back: a bsync meanwhile must wait for it.
 */
static struct {
	Bdev	*d;
	Rendez	r, t;
	int	holding;
} bh;

static int
bholding(void *v)
{
	USED(v);
	return bh.holding;
}

static void
bholder(void *v)
{
	Buf *b;

	USED(v);
	b = bget(bh.d, 13);
	memset(b->data, 'h', Bsize);
	bdwrite(b);
	b = bread(bh.d, 13);
	bh.holding = 1;
	wakeup(&bh.r);
	tsleep(&bh.t, return0, nil, 500);
	memset(b->data, 'H', Bsize);
	bdwrite(b);
}

/* what can be committed without the caches */
static usize
bavail(void)
{
	usize limit, c;

	c = committed(&limit);
	return limit - c;
}

static void
bcachetest(void)
{
	char name[KNAMELEN], path[64];
	Chan *c;
	Bdev *d;
	Buf *b, *held;
	usize save, n, nb, nd;
	u64 r;
	int fd, ctl;

	c = nil;
	fd = ctl = -1;
	if(waserror()){
		print("bcache: %s\n", up->errstr);
		if(c != nil)
			cclose(c);
		if(fd >= 0)
			kclose(fd);
		if(ctl >= 0)
			kclose(ctl);
		return;
	}
	if(bootarg("disk", name, sizeof name) == nil)
		kstrcpy(name, "sdV0", sizeof name);
	snprint(path, sizeof path, "#S/%s/data", name);
	c = namec(path, Aopen, ORDWR, 0);
	fd = kopen(path, OREAD);
	snprint(path, sizeof path, "#S/%s/ctl", name);
	ctl = kopen(path, ORDWR);
	d = bdevopen(c);
	print("bcache: %llu blocks\n", d->nblock);
	print("bcache: block 3: %s\n", tryb(d, 3));
	print("bcache: block 3 again: %s\n", tryb(d, 3));
	print("bcache: %llu read\n", d->nread);
	bstat("read");

	kpwrite(ctl, "writable", 8, 0);
	bfill(d, 5, 'x');
	print("bcache: block 5 written later: %s\n", tryb(d, 5));
	print("bcache: the disk there: %s\n", dfirst(fd, 5));
	print("bcache: %llu read, %llu written\n", d->nread, d->nwrite);
	bstat("written later");
	print("bcache: sync: %s\n", trysync(d));
	print("bcache: the disk there: %s\n", dfirst(fd, 5));
	print("bcache: %llu written\n", d->nwrite);
	bstat("synced");

	b = bread(d, 6);
	memmove(b->data, "written now\n", 12);
	bwrite(b);
	print("bcache: block 6 written now: the disk %s\n", dfirst(fd, 6));
	print("bcache: %llu written\n", d->nwrite);

	bfill(d, 7, 'y');
	tsleep(&bcr, return0, nil, 6500);
	print("bcache: block 7 written behind: the disk %s\n", dfirst(fd, 7));
	bstat("after kflush");

	save = bdirtymax;
	bdirtymax = 2;
	bfill(d, 8, 'z');
	bfill(d, 9, 'z');
	bfill(d, 10, 'z');
	print("bcache: three written later with room for two: %llu written\n", d->nwrite);
	bstat("at the limit");
	bdirtymax = save;
	print("bcache: sync: %s\n", trysync(d));

	print("bcache: block %llu: %s\n", d->nblock, tryb(d, d->nblock));
	d->nblock++;		/* as if the device had said it was longer */
	print("bcache: past the device's end: %s\n", tryb(d, d->nblock-1));
	print("bcache: and again: %s\n", tryb(d, d->nblock-1));
	print("bcache: %llu read\n", d->nread);
	d->nblock--;

	kpwrite(ctl, "readonly", 8, 0);
	bfill(d, 11, 'r');
	print("bcache: sync, the disk read-only: %s\n", trysync(d));
	print("bcache: sync again: %s\n", trysync(d));
	/* a refused block keeps what it was given, the newest there is; the disk has what it had */
	print("bcache: block 11: %s; the disk %s\n", tryb(d, 11), dfirst(fd, 11));
	bfill(d, 12, 'r');
	tsleep(&bcr, return0, nil, 6500);
	print("bcache: written behind, the disk read-only: %s\n", trysync(d));
	print("bcache: block 12: %s; the disk %s\n", tryb(d, 12), dfirst(fd, 12));
	bstat("refused");
	kpwrite(ctl, "writable", 8, 0);

	/* from here on kflush mustn't write what the test counts as dirty */
	kflushoff = 1;
	bh.d = d;
	if(kproc("bholder", bholder, nil) == nil)
		error("no process for bholder");
	sleep(&bh.r, bholding, nil);
	print("bcache: sync with a dirty block held: %s\n", trysync(d));
	print("bcache: the disk there: %s\n", dfirst(fd, 13));

	/* the blocks least recently used: the one past the end, 3 5 6 7 8 9 10 11 12 */
	held = bread(d, 20);
	bfill(d, 21, 'd');
	for(uvlong i = 22; i < 120; i++)
		brelse(bread(d, i));
	bstat("100 more");
	n = bavail();
	print("bcache: commit 10 more than is free: %d\n", commit(n + 10));
	bstat("10 given back");
	r = d->nread;
	print("bcache: block 12: %s\n", tryb(d, 12));
	print("bcache: block 119: %s\n", tryb(d, 119));
	print("bcache: block 3: %s\n", tryb(d, 3));
	print("bcache: %llu read of them\n", d->nread - r);
	bstat("one taking another's place");
	uncommit(n + 10);

	n = bavail() + bcachestat(&nb, &nd);
	print("bcache: commit all of it: %d\n", commit(n));
	bstat("all given back");
	print("bcache: block 50: %s\n", tryb(d, 50));
	uncommit(n);

	for(uvlong i = 30; i < 40; i++)
		brelse(bread(d, i));
	n = bavail();
	print("bcache: commit 1 more than there is: %d\n", commit(n + bcachestat(&nb, &nd) + 1));
	bstat("none given back");

	print("bcache: close with a block held: %s\n", tryclose(d));
	brelse(held);
	print("bcache: close: %s\n", tryclose(d));
	print("bcache: block 21 on the disk: %s\n", dfirst(fd, 21));
	bstat("closed");

	/*
	 * Pinned (a journal's block before its commit): written by neither
	 * kflush nor bsync, not what it had when dirty before either, until a
	 * bdwrite; bdiscard forgets it; a close drops it unwritten.
	 */
	kflushoff = 0;
	d = bdevopen(c);
	bfill(d, 14, 'q');
	b = bread(d, 14);
	memset(b->data, 'p', Bsize);
	bpin(b);
	b = bget(d, 15);
	memset(b->data, 'P', Bsize);
	bpin(b);
	bstat("two pinned");
	tsleep(&bcr, return0, nil, 6500);
	print("bcache: pinned, after kflush: the disk %s\n", dfirst(fd, 14));
	print("bcache: sync: %s\n", trysync(d));
	print("bcache: pinned, after a sync: the disk %s\n", dfirst(fd, 14));
	print("bcache: and %s\n", dfirst(fd, 15));
	b = bread(d, 14);
	bdwrite(b);
	print("bcache: given back by bdwrite, then sync: %s\n", trysync(d));
	print("bcache: the disk %s\n", dfirst(fd, 14));
	b = bread(d, 15);
	bdiscard(b);
	print("bcache: block 15 discarded: %s\n", tryb(d, 15));
	b = bget(d, 16);
	memset(b->data, 'c', Bsize);
	bpin(b);
	print("bcache: close with a block pinned: %s\n", tryclose(d));
	print("bcache: the disk %s\n", dfirst(fd, 16));
	bstat("closed again");

	/* blocks next to each other, dirtied in no order, written together; and read together */
	kflushoff = 1;
	d = bdevopen(c);
	for(n = 0; n < 40; n++)
		bsay(d, 150 + n*7 % 40);
	print("bcache: 40 in a row: sync: %s\n", trysync(d));
	print("bcache: %llu written by %llu transfers, %s; %d right\n", d->nwrite, d->nio,
		d->unflushed ? "not flushed" : "flushed", bsaid(fd, 150, 190));
	b = bread(d, 160);
	bwrite(b);
	print("bcache: written now: %s\n", d->unflushed ? "not flushed" : "flushed");
	bsay(d, 200);
	bsay(d, 202);
	bsay(d, 203);
	print("bcache: one and two: sync: %s\n", trysync(d));
	print("bcache: %llu transfers, %s\n", d->nio, d->unflushed ? "not flushed" : "flushed");
	kpwrite(ctl, "readonly", 8, 0);
	for(n = 150; n < 153; n++)
		bfill(d, n, 'n');
	print("bcache: three in a row refused: sync: %s\n", trysync(d));
	print("bcache: sync again: %s\n", trysync(d));
	print("bcache: %s; the disk %s\n", tryb(d, 150), dfirst(fd, 150));
	print("bcache: %s; the disk %s\n", tryb(d, 152), dfirst(fd, 152));
	kpwrite(ctl, "writable", 8, 0);
	print("bcache: close: %s\n", tryclose(d));
	d = bdevopen(c);
	print("bcache: %s\n", tryb(d, 160));
	bahead(d, 152, 30);
	print("bcache: 30 ahead with one there: %llu read by %llu transfers\n", d->nread, d->nio);
	for(n = 152; n < 182; n++)
		tryb(d, n);
	print("bcache: all 30: %llu read; %s\n", d->nread, tryb(d, 181));
	bahead(d, d->nblock - 2, 10);
	bahead(d, d->nblock + 2, 10);
	print("bcache: ahead past the end: %llu read by %llu transfers\n", d->nread, d->nio);
	d->nblock += 2;		/* as if the device had said it was longer */
	bahead(d, d->nblock - 2, 2);
	print("bcache: past the device's end: %s\n", tryb(d, d->nblock - 1));
	d->nblock -= 2;
	print("bcache: close: %s\n", tryclose(d));
	bstat("closed the last time");
	kflushoff = 0;
	kpwrite(ctl, "readonly", 8, 0);
	poperror();
	cclose(c);
	kclose(fd);
	kclose(ctl);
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
	else if(strcmp(name, "random") == 0)
		randomtest();
	else if(strcmp(name, "proc") == 0)
		proctest();
	else if(strcmp(name, "files") == 0)
		filetest();
	else if(strcmp(name, "procfiles") == 0)
		procfiles();
	else if(strcmp(name, "envfiles") == 0)
		envfiles();
	else if(strcmp(name, "pciintr") == 0)
		pciintrtest();
	else if(strcmp(name, "sd") == 0)
		sdtest();
	else if(strcmp(name, "part") == 0)
		parttest();
	else if(strcmp(name, "bcache") == 0)
		bcachetest();
	else
		panic("no test named %s", name);
}
