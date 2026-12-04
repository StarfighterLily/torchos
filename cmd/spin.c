#include <u.h>
#include <libc.h>

/*
 * spin [-ft] [-c cpu] [n [rounds]]: busy work in n processes at once
 * (Flare's spin), to keep every CPU busy and to show damage if a switch or
 * a move between CPUs lost anything: each does the same sums over memory
 * of its own, yielding after each round, and their checksums must agree,
 * with each other and from run to run. A part of the sum is kept in the
 * SIMD registers from round to round. -f: each round in a child, so that
 * its memory is copied on write. -c: all on that CPU. -t: say how long it
 * took, in milliseconds.
 */

enum {
	Words	= 8192,		/* 64 KB each */
	Maxn	= 64,
};

static int fflag;
static u64 mem[Words];

static u64
round(u64 x)
{
	for(int k = 0; k < 8; k++)
		for(int i = 0; i < Words; i++){
			x = x*6364136223846793005ULL + 1442695040888963407ULL;
			x ^= mem[i] >> 7;
			mem[i] += x;
		}
	return x;
}

/* xmm9 across a round and a yield: programs here hardly use it, so only a switch can change it */
static u64
keep(u64 x, u64 was)
{
	u64 v;

#ifdef __x86_64__
	__asm__ volatile("movq %0, %%xmm9" : : "r"(was) : "xmm9");
	sleep(0);
	__asm__ volatile("movq %%xmm9, %0" : "=r"(v));
#else
	__asm__ volatile("fmov d9, %0" : : "r"(was) : "v9");
	sleep(0);
	__asm__ volatile("fmov %0, d9" : "=r"(v));
#endif
	return x + v;
}

/* the same round done by a child, on its copy of the memory, and then by us */
static u64
inchild(u64 x)
{
	u64 y;
	int p[2];

	if(pipe(p) < 0)
		exits("pipe");
	switch(rfork(RFPROC|RFFDG)){
	case -1:
		exits("rfork");
	case 0:
		y = round(x);
		write(p[0], &y, sizeof y);
		exits(nil);
	}
	x = round(x);
	if(read(p[1], &y, sizeof y) != sizeof y || y != x)
		exits("a child's sum differs");
	close(p[0]);
	close(p[1]);
	waitpid();
	return x;
}

static u64
work(int rounds)
{
	u64 x;

	x = 1;
	for(int i = 0; i < rounds; i++){
		x = fflag ? inchild(x) : round(x);
		x = keep(x, i);
	}
	return x;
}

static void
usage(void)
{
	fprint(2, "usage: spin [-ft] [-c cpu] [n [rounds]]\n");
	exits("usage");
}

void
main(int argc, char **argv)
{
	char *cpu, name[32], msg[32];
	int n, rounds, p[2], fd, tflag;
	u64 sum, got;
	vlong t;
	Waitmsg *w;

	cpu = nil;
	tflag = 0;
	ARGBEGIN{
	case 'c':
		cpu = EARGF(usage());
		break;
	case 'f':
		fflag = 1;
		break;
	case 't':
		tflag = 1;
		break;
	default:
		usage();
	}ARGEND
	n = argc > 0 ? atoi(argv[0]) : 1;
	rounds = argc > 1 ? atoi(argv[1]) : 100;
	if(argc > 2 || n < 1 || n > Maxn || rounds < 1)
		usage();
	if(cpu != nil){
		snprint(name, sizeof name, "/proc/%d/ctl", getpid());
		snprint(msg, sizeof msg, "wired %s", cpu);
		if((fd = open(name, OWRITE)) < 0 || write(fd, msg, strlen(msg)) < 0){
			fprint(2, "spin: wired %s: %r\n", cpu);
			exits("wired");
		}
		close(fd);
	}
	if(pipe(p) < 0){
		fprint(2, "spin: pipe: %r\n");
		exits("pipe");
	}
	t = nsec();
	for(int i = 0; i < n; i++)
		switch(rfork(RFPROC|RFFDG)){
		case -1:
			fprint(2, "spin: rfork: %r\n");
			exits("rfork");
		case 0:
			got = work(rounds);
			write(p[0], &got, sizeof got);
			exits(nil);
		}
	sum = 0;
	for(int i = 0; i < n; i++){
		if((w = wait()) == nil || w->msg[0] != 0){
			fprint(2, "spin: %s\n", w != nil ? w->msg : "a process lost");
			exits("lost");
		}
		free(w);
		if(read(p[1], &got, sizeof got) != sizeof got)
			exits("read");
		if(i > 0 && got != sum){
			fprint(2, "spin: the sums differ: %llx and %llx\n", sum, got);
			exits("sum");
		}
		sum = got;
	}
	print("%llx\n", sum);
	if(tflag)
		print("%lld ms\n", (nsec() - t) / 1000000);
	exits(nil);
}
