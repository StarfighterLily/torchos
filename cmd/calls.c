#include <u.h>
#include <libc.h>

/*
 * calls: the system calls, each tried as it should be used and as it
 * shouldn't, printing what happened (Flare's calls, for the native
 * kernel). Children that fault on purpose are run and their ends reported.
 * Everything printed is the same on every run: no pids, times or
 * addresses that move with the build.
 */

static char buf[8192];
static volatile int forever = 1;
extern char end[];
void main(int, char**);

/* the next child's end: its status, or "" for success; checks the pid */
static char*
waitfor(int pid)
{
	static char msg[512];
	char *p;
	int n, f;

	n = await(msg, sizeof msg - 1);
	if(n < 0){
		snprint(msg, sizeof msg, "await: %r");
		return msg;
	}
	msg[n] = 0;
	if(atoi(msg) != pid)
		print("waitfor: wanted %d, got %s\n", pid, msg);
	/* skip pid utime stime realtime */
	p = msg;
	for(f = 0; f < 4 && *p != 0; f++){
		while(*p != ' ' && *p != 0)
			p++;
		while(*p == ' ')
			p++;
	}
	return p;
}

/* a fault's note from the word starting with field on, which moves with the build, cut off */
static char*
cut(char *s, char *field)
{
	char *p;
	int n;

	n = strlen(field);
	for(p = s; *p != 0; p++)
		if(*p == ' ' && strncmp(p + 1, field, n) == 0){
			p[0] = '\'';
			p[1] = 0;
			break;
		}
	return s;
}

/* recursion with no end, 64 KB a call: the stack grows to its 16 MB and faults below it */
static int
deep(int n)
{
	volatile char big[64*1024];

	big[0] = n;
	if(forever)
		return deep(n + 1) + big[0];
	return 0;
}

static void
files(void)
{
	int fd, fd2;
	long n;

	fd = open("/lib/motd", OREAD);
	n = read(fd, buf, sizeof buf);
	print("read /lib/motd: %ld bytes: %.*s", n, (int)n, buf);
	print("read at the end: %ld\n", read(fd, buf, sizeof buf));
	print("seek to 7: %lld; ", seek(fd, 7, 0));
	n = read(fd, buf, 5);
	print("then 5 bytes: %.*s\n", (int)n, buf);
	fd2path(fd, buf, sizeof buf);
	print("fd2path: %s\n", buf);
	fd2 = dup(fd, -1);
	print("dup: %d; pread of it at 0: ", fd2);
	n = pread(fd2, buf, 5, 0);
	print("%.*s\n", (int)n, buf);
	close(fd2);
	close(fd);
	n = stat("/lib/motd", (uchar*)buf, sizeof buf);
	print("stat /lib/motd: %ld bytes, length %d\n", n, (uchar)buf[33] | (uchar)buf[34] << 8);
	print("stat with 10 bytes of room: %d (the size it needs: %d)\n", stat("/lib/motd", (uchar*)buf, 10),
		((uchar)buf[0] | (uchar)buf[1] << 8) + 2);
	chdir("/lib");
	fd = open("motd", OREAD);
	fd2path(fd, buf, sizeof buf);
	print("chdir /lib, open motd: %s\n", buf);
	close(fd);
	chdir("/");
}

static void
errors(void)
{
	char *argv[] = {"x", nil, nil};

	print("open /nonesuch: %d %r\n", open("/nonesuch", OREAD));
	print("open /lib/motd to write: %d %r\n", open("/lib/motd", OWRITE));
	print("read fd 99: %ld %r\n", read(99, buf, 1));
	print("close fd 99: %d %r\n", close(99));
	print("read into nil: %ld %r\n", pread(0, nil, 10, 0));
	print("read into the text: %ld %r\n", pread(open("/lib/motd", OREAD), (void*)main, 10, 0));
	print("open of a name at 0x10: %d %r\n", open((char*)0x10, OREAD));
	print("open of a name in the kernel: %d %r\n", open((char*)0xffffffff80000000UL, OREAD));
	print("write a negative count: %ld %r\n", write(1, buf, -1));
	print("seek fd 1 to -5: %lld %r\n", seek(1, -5, 0));
	print("exec /lib/motd: %d %r\n", exec("/lib/motd", argv));
	print("exec /nonesuch: %d %r\n", exec("/nonesuch", argv));
	print("exec /bin (a directory): %d %r\n", exec("/bin", argv));
	print("exec with argv at 0x10: %d %r\n", exec("/bin/hello", (char**)0x10));
	argv[1] = (char*)0x10;
	print("exec with an argument at 0x10: %d %r\n", exec("/bin/hello", argv));
	argv[1] = nil;
	print("await with no children: %d %r\n", await(buf, sizeof buf));
	print("pipe into nil: %d %r\n", pipe(nil));
	werrstr("set by %s", "werrstr");
	print("werrstr then %%r: %r\n");

	/* what the kernel's review found: none of these may hurt the kernel */
	print("create /: %d %r\n", create("/", OWRITE, 0666));
	print("notify with a handler in the kernel: %d %r\n", notify((void(*)(void*, char*))0xffffffff80000000UL));
	print("notify with a handler past user memory: %d %r\n", notify((void(*)(void*, char*))0x800000000000UL));
	{
		/* NT set by popf, then a system call: iretq with NT set would fault in the kernel */
		u64 f;
		__asm__ volatile("pushfq; popq %0" : "=r"(f));
		f |= 1<<14;
		__asm__ volatile("pushq %0; popfq" : : "r"(f) : "cc");
		nsec();
		__asm__ volatile("pushfq; popq %0" : "=r"(f));
		print("a call with NT set: back, NT %s\n", f & (1<<14) ? "still set" : "cleared");
	}
}

/* free pages, from /dev/sysstat's memory line, after fifty children have run hello quietly */
static long
freeafter(void)
{
	char *args[] = {"hello", nil}, *p;
	int fd, pid;
	long n;

	for(int i = 0; i < 50; i++){
		pid = rfork(RFPROC|RFFDG);
		if(pid == 0){
			close(1);
			open("/dev/null", OWRITE);
			exec("/bin/hello", args);
			exits("exec");
		}
		waitfor(pid);
	}
	fd = open("/dev/sysstat", OREAD);
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	p = strstr(buf, " free ");
	return p != nil ? atoi(p + 6) : -1;
}

static void
procs(void)
{
	char *args[4];
	int pid;
	vlong t0, t1;
	char *top;

	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		print("in the child\n");
		exits("bye");
	}
	print("child ended: %s\n", waitfor(pid));
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0)
		exits(nil);
	print("a child's success: %s\n", waitfor(pid));

	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		args[0] = "hello";
		args[1] = "one";
		args[2] = "two words";
		args[3] = nil;
		exec("/bin/hello", args);
		print("exec failed: %r\n");
		exits("exec");
	}
	print("hello ended: %s\n", waitfor(pid));

	/* a #! script: the interpreter, its argument, the script, then the rest; and with no arguments at all */
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		args[0] = "script";
		args[1] = "a";
		args[2] = nil;
		exec("/bin/script", args);
		print("exec failed: %r\n");
		exits("exec");
	}
	print("script ended: %s\n", waitfor(pid));
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		args[0] = nil;
		exec("/bin/script", args);
		print("exec failed: %r\n");
		exits("exec");
	}
	print("script with no arguments ended: %s\n", waitfor(pid));

	/* a child changing its memory doesn't change the parent's */
	buf[0] = 'P';
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		buf[0] = 'C';
		exits(buf[0] == 'C' ? nil : "not changed");
	}
	waitfor(pid);
	print("after the child wrote: %c\n", buf[0]);

	t0 = nsec();
	sleep(100);
	t1 = nsec();
	print("sleep 100: %s\n", t1 - t0 >= 100000000 && t1 - t0 < 400000000 ? "ok" : "bad");
	print("pid in Tos and /dev/pid agree: ");
	{
		int fd = open("/dev/pid", OREAD);
		long n = read(fd, buf, sizeof buf - 1);
		buf[n > 0 ? n : 0] = 0;
		close(fd);
		print("%s\n", atoi(buf) == getpid() ? "ok" : "bad");
	}

	/*
	 * Fifty children, each running hello: memory must come back to what
	 * it was. The first round may keep page tables for kernel stacks, as
	 * the kernel keeps them; the second must leave nothing.
	 */
	print("children leave nothing behind: %s\n", freeafter() == freeafter() ? "ok" : "bad");

	/* brk: a megabyte more, written all through, then given back */
	top = (char*)((((uintptr)&end) + 4095) & ~4095UL);
	print("brk up a megabyte: %d; ", brk(top + 1024*1024));
	memset(top, 'x', 1024*1024);
	print("written; brk back: %d\n", brk(top));
	print("brk below BSS: %d %r\n", brk((void*)0x1000));
}

/* from /dev/sysstat: free pages, the commit limit and the pages committed */
static void
sysstat(long *nfree, long *limit, long *comm)
{
	char *p;
	int fd;
	long n;

	fd = open("/dev/sysstat", OREAD);
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	p = strstr(buf, " free ");
	*nfree = p != nil ? strtol(p + 6, nil, 10) : -1;
	p = strstr(buf, "commit limit ");
	*limit = p != nil ? strtol(p + 13, nil, 10) : -1;
	p = strstr(buf, " committed ");
	*comm = p != nil ? strtol(p + 11, nil, 10) : -1;
}

/* three pages, written by the parent and children after rfork has shared them */
static char cow[3*4096] __attribute__((aligned(4096)));

/* n children, each writing on all of cow and some stack; then free pages and commit */
static void
writers(int n, long *nfree, long *comm)
{
	long limit;
	int pid;

	for(int i = 0; i < n; i++){
		pid = rfork(RFPROC|RFFDG);
		if(pid == 0){
			memset(cow, 'c', sizeof cow);
			forever = 0;
			deep(0);	/* one frame, 64 KB down the stack */
			exits(nil);
		}
		waitfor(pid);
	}
	sysstat(nfree, &limit, comm);
}

/*
 * Memory: copy-on-write rfork and commit (docs/kernel.md). What's
 * committed moves with the build, so only how it moves is printed.
 */
static void
memory(void)
{
	char *top, *args[] = {"hello", nil};
	long f0, f1, c0, c1, limit, c, n;
	int p[2], pid;

	/* each side's writes after rfork, its own and the kernel's for a read, are its alone */
	strcpy(cow, "parent");
	cow[4096] = 'P';
	strcpy(cow + 8192, "kernel");
	pipe(p);
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		close(p[1]);
		if(read(p[0], cow + 4096, 5) != 5)
			exits("read");
		if(strcmp(cow, "parent") != 0)
			exits("the parent's write reached the child");
		if(memcmp(cow + 4096, "hello", 5) != 0)
			exits("the read didn't reach the child");
		strcpy(cow, "child");
		strcpy(cow + 8192, "child's");
		exits(nil);
	}
	close(p[0]);
	strcpy(cow, "PARENT");
	write(p[1], "hello", 5);
	close(p[1]);
	print("copy-on-write: the child's end: %s\n", waitfor(pid));
	print("the parent's pages after: %s %c %s\n", cow, cow[4096], cow + 8192);

	/* the parent's kernel write while the child holds the page */
	strcpy(cow, "shared");
	pipe(p);
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		close(p[1]);
		read(p[0], buf, 1);	/* until the parent has read */
		exits(strcmp(cow, "shared") == 0 ? nil : "the parent's read reached the child");
	}
	write(p[1], "x", 1);
	close(p[1]);
	pipe(p);
	write(p[1], "mine", 5);
	read(p[0], cow, 5);
	close(p[0]);
	close(p[1]);
	print("the parent reads into a shared page: %s, the child's end: %s\n", cow, waitfor(pid));

	/* children writing on everything they were given leave nothing behind, frames or commit */
	writers(150, &f0, &c0);
	writers(150, &f1, &c1);
	print("150 children writing on shared pages, twice: free the same %s, committed the same %s\n",
		f0 == f1 ? "ok" : "bad", c0 == c1 ? "ok" : "bad");

	/* commit */
	sysstat(&f0, &limit, &c);
	print("commit: a limit, and less than it committed: %s\n", limit > 0 && c > 0 && c < limit ? "ok" : "bad");
	top = (char*)((((uintptr)&end) + 4095) & ~4095UL);
	print("brk past the limit: %d %r\n", brk(top + (limit - c + 16) * 4096));
	sysstat(&f1, &limit, &c1);
	print("and nothing committed for it: %s\n", c1 == c ? "ok" : "bad");

	/* more than half what's left: the child's copy can't be committed */
	n = (limit - c) * 3 / 5;
	print("brk up three fifths of what's left: %d\n", brk(top + n * 4096));
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0)
		exits(nil);
	print("rfork then: %d %r\n", pid < 0 ? -1 : 0);
	if(pid > 0)
		waitfor(pid);
	print("brk back: %d; ", brk(top));
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0)
		exits(nil);
	print("rfork: %s\n", waitfor(pid));

	/* a child leaving itself almost nothing: exec fails and it's still there to say so; its stack can't grow */
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		sysstat(&f0, &limit, &c);
		if(brk(top + (limit - c - 8) * 4096) < 0)
			exits("brk");
		exec("/bin/hello", args);
		print("exec with 8 pages left: %r\n");
		forever = 1;
		deep(0);
		exits("deep returned");
	}
	print("then recursion: %s\n", waitfor(pid));
	sysstat(&f1, &limit, &c1);
	print("all of it given back: %s\n", c1 == c0 ? "ok" : "bad");
}

static void
pipes(void)
{
	int fd[2], pid;
	long n, total;
	u32 sum, want;

	print("pipe: %d; ", pipe(fd));
	write(fd[0], "one way", 7);
	n = read(fd[1], buf, sizeof buf);
	print("%.*s; ", (int)n, buf);
	write(fd[1], "the other", 9);
	n = read(fd[0], buf, sizeof buf);
	print("%.*s\n", (int)n, buf);
	fd2path(fd[0], buf, sizeof buf);
	print("pipe's ends: %s ", buf);
	fd2path(fd[1], buf, sizeof buf);
	print("%s\n", buf);

	/* 100 KB from a child, more than the pipe holds at once */
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		close(fd[1]);
		for(int i = 0; i < 100*1024; i += n){
			n = 100*1024 - i;
			if(n > (long)sizeof buf)
				n = sizeof buf;
			for(long j = 0; j < n; j++)
				buf[j] = (i + j) * 7;
			write(fd[0], buf, n);
		}
		exits(nil);
	}
	close(fd[0]);
	total = 0;
	sum = want = 0;
	while((n = read(fd[1], buf, 1000)) > 0){
		for(long i = 0; i < n; i++)
			sum = sum*31 + (uchar)buf[i];
		total += n;
	}
	for(int i = 0; i < 100*1024; i++)
		want = want*31 + (uchar)(i * 7);
	print("100 KB through a pipe: %ld bytes, %s, then end of file: %ld\n", total, sum == want ? "the same" : "different", n);
	waitfor(pid);
	close(fd[1]);

	/* writing with nobody to read: the note, and the write fails */
	pipe(fd);
	close(fd[1]);
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		write(fd[0], "x", 1);
		exits("wrote");
	}
	print("write to a pipe with no reader: %s\n", waitfor(pid));
	close(fd[0]);
}

/* a sum with its value in SSE registers throughout: no calls in the loop, so a switch can only be preemption */
static double
harmonic(int n, double k)
{
	double s;

	s = 0;
	for(int i = 1; i <= n; i++)
		s += k / i;
	return s;
}

static void
setmxcsr(u32 v)
{
	__asm__ volatile("ldmxcsr %0" : : "m"(v));
}

/*
 * Two processes doing floating point at once, switched by the clock in
 * the middle of their loops: each must get what it got alone. The child
 * rounds toward zero, so its MXCSR reaching the parent would show too.
 */
static void
fpu(void)
{
	double want, got, cwant;
	int pid;

	want = harmonic(3000000, 1.0);
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		setmxcsr(0x7f80);		/* round toward zero, exceptions masked */
		cwant = harmonic(3000000, 3.0);
		for(int i = 0; i < 4; i++)
			if(harmonic(3000000, 3.0) != cwant)
				exits("child's sums differ");
		exits(nil);
	}
	got = 0;
	for(int i = 0; i < 4; i++){
		got = harmonic(3000000, 1.0);
		if(got != want)
			break;
	}
	print("floating point in two processes at once: %s; the child: %s\n", got == want ? "the same" : "different",
		waitfor(pid));
}

/* a child that does something fatal; its end is reported */
static void
fatal(char *what)
{
	int pid;
	volatile int zero;
	char *volatile p;

	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		zero = 0;
		p = nil;
		if(strcmp(what, "nil") == 0)
			print("%d\n", *(volatile int*)p);
		else if(strcmp(what, "text") == 0)
			*(volatile char*)main = 0;
		else if(strcmp(what, "data exec") == 0)
			((void(*)(void))buf)();
		else if(strcmp(what, "divide") == 0)
			print("%d\n", 100 / zero);	/* not 1/zero, which clang makes a comparison */
		else if(strcmp(what, "illegal") == 0)
			__asm__ volatile("ud2");
		else if(strcmp(what, "breakpoint") == 0)
			__asm__ volatile("int3");
		else if(strcmp(what, "kernel") == 0)
			*(volatile char*)0xffffffff80000000UL = 0;
		else if(strcmp(what, "bad call") == 0){
			register long rax __asm__("rax") = 999;
			__asm__ volatile("syscall" : "+r"(rax) : : "rcx", "r11", "memory");
		}else if(strcmp(what, "deep") == 0)
			print("%d\n", deep(0));
		exits("survived");
	}
	/* addresses in this program move with its build: only nil's and the kernel's are kept */
	print("%s: %s\n", what, cut(waitfor(pid), strcmp(what, "nil") == 0 || strcmp(what, "kernel") == 0 ? "pc=" : "addr="));
}

static void
faults(void)
{
	fatal("nil");
	fatal("text");
	fatal("data exec");
	fatal("divide");
	fatal("illegal");
	fatal("breakpoint");
	fatal("kernel");
	fatal("bad call");
	fatal("deep");
}

/* the note a handler saw, reported by a child that leaves right after */
static char notedtext[16];

static void
catch(void *u, char *note)
{
	USED(u);
	strecpy(notedtext, notedtext + sizeof notedtext, note);
	noted(NCONT);
}

/*
 * #p (N3): a directory per process read through dirread; its own status;
 * kill written to a child's ctl ends it uncatchably; a note to a child's
 * own note group is caught.
 */
static void
procdev(void)
{
	char pbuf[64];
	long n;
	int fd, pid;
	Dir *d;

	/* dirread of #p: its directories are the processes, this one among them */
	fd = open("#p", OREAD);
	n = dirread(fd, &d);
	close(fd);
	if(n < 0){
		print("dirread #p lists this process: %r\n");
	}else{
		int me = 0;
		char mebuf[16];
		snprint(mebuf, sizeof mebuf, "%d", getpid());
		for(int i = 0; i < n; i++)
			if((d[i].qid.type & QTDIR) && strcmp(d[i].name, mebuf) == 0)
				me++;
		print("dirread #p lists this process: %s\n", me == 1 ? "ok" : "bad");
		free(d);
	}

	/* its own status reads name state parent memory */
	snprint(pbuf, sizeof pbuf, "#p/%d/status", getpid());
	fd = open(pbuf, OREAD);
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	print("status names calls: %s\n", strncmp(buf, "calls ", 6) == 0 ? "ok" : "bad");

	/* kill, written to a child's ctl, ends it uncatchably */
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		sleep(5000);
		exits("survived");
	}
	snprint(pbuf, sizeof pbuf, "#p/%d/ctl", pid);
	fd = open(pbuf, OWRITE);
	write(fd, "kill", 4);
	close(fd);
	print("kill via ctl: %s\n", waitfor(pid));

	/* notepg: a note to a child's own note group is caught */
	pid = rfork(RFPROC|RFFDG|RFNOTEG);
	if(pid == 0){
		notify(catch);
		sleep(5000);
		exits(notedtext);
	}
	snprint(pbuf, sizeof pbuf, "#p/%d/notepg", pid);
	fd = open(pbuf, OWRITE);
	write(fd, "ping", 4);
	close(fd);
	print("notepg caught: %s\n", waitfor(pid));
}

/*
 * #e (N3): the environment. Variables are reached through /env; a copy
 * (RFENVG) shields the parent, a clean group (RFCENVG) starts with none,
 * the default shares them, and a variable can be removed.
 */
static void
env(void)
{
	int fd, pid, n;
	long nr;
	Dir *d;

	/* a variable set through /env reads back */
	fd = create("/env/home", OWRITE, 0666);
	write(fd, "/home", 5);
	close(fd);
	fd = open("/env/home", OREAD);
	nr = read(fd, buf, sizeof buf - 1);
	close(fd);
	buf[nr > 0 ? nr : 0] = 0;
	print("env: /env/home reads: %s\n", strcmp(buf, "/home") == 0 ? "ok" : "bad");

	/* RFENVG copies: a child's change stays in its copy */
	pid = rfork(RFPROC|RFFDG|RFENVG);
	if(pid == 0){
		fd = create("/env/home", OWRITE, 0666);
		write(fd, "/usr/local", 10);
		close(fd);
		exits(nil);
	}
	waitfor(pid);
	fd = open("/env/home", OREAD);
	nr = read(fd, buf, sizeof buf - 1);
	close(fd);
	buf[nr > 0 ? nr : 0] = 0;
	print("env: RFENVG copies: %s\n", strcmp(buf, "/home") == 0 ? "ok" : "bad");

	/* a file open on a variable before RFENVG is that variable in the copy, whatever else is there */
	fd = create("/env/other", OWRITE, 0666);
	write(fd, "other", 5);
	close(fd);
	fd = open("/env/home", OREAD);
	pid = rfork(RFPROC|RFFDG|RFENVG);
	if(pid == 0){
		nr = pread(fd, buf, sizeof buf - 1, 0);
		buf[nr > 0 ? nr : 0] = 0;
		exits(strcmp(buf, "/home") == 0 ? nil : buf);
	}
	close(fd);
	print("env: an open variable after RFENVG: %s\n", waitfor(pid));
	remove("/env/other");

	/* RFCENVG: a clean group starts with none */
	pid = rfork(RFPROC|RFFDG|RFCENVG);
	if(pid == 0){
		fd = open("/env/home", OREAD);
		exits(fd < 0 ? nil : "not empty");
	}
	print("env: RFCENVG starts empty: %s\n", waitfor(pid));

	/* the default shares: a child's change is seen together */
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		fd = create("/env/tmp", OWRITE, 0666);
		write(fd, "x", 1);
		close(fd);
		exits(nil);
	}
	waitfor(pid);
	fd = open("/env/tmp", OREAD);
	nr = read(fd, buf, sizeof buf - 1);
	close(fd);
	print("env: shared by default: %s\n", nr == 1 && buf[0] == 'x' ? "ok" : "bad");

	/* a variable removed is gone, and /env lists what's left */
	remove("/env/home");
	fd = open("/env", OREAD);
	nr = dirread(fd, &d);
	close(fd);
	n = 0;
	for(int i = 0; i < nr; i++)
		if(strcmp(d[i].name, "tmp") == 0)
			n++;
	if(nr > 0)
		free(d);
	print("env: /env lists what's left: %s\n", n == 1 ? "ok" : "bad");
}

/* is name there? */
static int
exists(char *name)
{
	Dir d;

	return dirstat(name, &d) == 0;
}

/*
 * The namespace (N4): bind's flags and refusals, a union walked and read,
 * and the three namespaces rfork gives: shared by default, a copy with
 * RFNAMEG, a clean one with RFCNAMEG; and RFNOMNT.
 */
static void
names(void)
{
	Dir *d;
	long nr;
	int fd, pid, n;

	print("bind a file on a directory: %d %r\n", bind("/lib/motd", "/n", MREPL));
	print("bind -a a file: %d %r\n", bind("/lib/motd", "/lib/startup", MAFTER));
	print("bind a bad flag: %d %r\n", bind("/lib", "/n", MORDER));
	print("bind a bad flag: %d %r\n", bind("/lib", "/n", 0x100));
	print("unmount what isn't: %d %r\n", unmount(nil, "/n"));
	print("unmount a stranger: %d %r\n", unmount("/lib", "/dev"));
	print("bind with a bad pointer: %d %r\n", bind((char*)8, "/n", MREPL));

	/* /n as /lib's and /sys's union: a walk finds each, a read lists both */
	bind("/lib", "/n", MREPL);
	bind("/sys", "/n", MAFTER);
	print("union: /n/motd %d, /n/man %d, /n/nonesuch %d\n", exists("/n/motd"), exists("/n/man"), exists("/n/nonesuch"));
	fd = open("/n", OREAD);
	nr = dirread(fd, &d);
	n = 0;
	for(int i = 0; i < nr; i++)
		if(strcmp(d[i].name, "motd") == 0 || strcmp(d[i].name, "man") == 0)
			n++;
	if(nr > 0)
		free(d);
	print("union read: %ld entries, motd and man among them: %d\n", nr, n);
	/* read again from the start: the same entries */
	seek(fd, 0, 0);
	n = dirread(fd, &d);
	if(n > 0)
		free(d);
	close(fd);
	print("union read after seek 0: %s\n", n == nr ? "the same" : "different");
	print("create without MCREATE: %d %r\n", create("/n/x", OWRITE, 0666));
	print("remove a mount point: %d %r\n", remove("/n"));
	fd = open("/n", OREAD);
	print("a union read into 10 bytes: %ld %r\n", read(fd, buf, 10));
	close(fd);

	/* shared: a child's bind is seen here */
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		unmount("/lib", "/n");
		exits(nil);
	}
	waitfor(pid);
	print("shared by default: /n/motd %d\n", exists("/n/motd"));

	/* RFNAMEG: a copy; the child's unmount stays in it */
	pid = rfork(RFPROC|RFFDG|RFNAMEG);
	if(pid == 0){
		unmount(nil, "/n");
		exits(exists("/n/man") ? "not unmounted" : nil);
	}
	print("RFNAMEG child: %s\n", waitfor(pid));
	print("RFNAMEG copies: /n/man %d\n", exists("/n/man"));

	/* RFCNAMEG: nothing bound, / still the root */
	pid = rfork(RFPROC|RFFDG|RFCNAMEG);
	if(pid == 0)
		exits(exists("/n/man") || exists("/dev/cons") || !exists("/lib/motd") ? "not clean" : nil);
	print("RFCNAMEG: %s\n", waitfor(pid));

	/* RFNOMNT: no #x names, binds of the rest still work */
	pid = rfork(RFPROC|RFFDG|RFNOMNT);
	if(pid == 0){
		if(open("#c/cons", OREAD) >= 0)
			exits("#c opened");
		errstr(buf, sizeof buf);
		if(bind("/lib", "/n", MBEFORE) < 0)
			exits("bind refused");
		if(unmount(nil, "/n") == 0)
			exits("unmounted");
		if(rfork(RFCNAMEG) == 0)
			exits("a clean namespace");
		exits(buf);
	}
	print("RFNOMNT, and no unmount or RFCNAMEG under it: %s\n", waitfor(pid));
	unmount(nil, "/n");
	print("unmounted: /n/man %d\n", exists("/n/man"));
}

/* post fd as name in /srv: the create's descriptor, or -1 */
static int
post(char *name, int fd, int mode)
{
	char num[16];
	int sfd;

	if((sfd = create(name, mode, 0600)) < 0)
		return -1;
	snprint(num, sizeof num, "%d", fd);
	if(write(sfd, num, strlen(num)) < 0){
		print("post %s: %r\n", name);
		close(sfd);
		return -1;
	}
	return sfd;
}

/*
 * #s (N4): a pipe's end posted, opened by name in another process and
 * talked through; the refusals; a post removed, and one made ORCLOSE
 * going with its descriptor.
 */
static void
srv(void)
{
	char num[16];
	int p[2], fd, sfd, pid, r;
	long n;

	/* process 1's namespace is the kernel's, without /srv */
	if(bind("#s", "/srv", MREPL|MCREATE) < 0)
		print("srv: bind #s: %r\n");

	/* a pipe's writing end, posted and then closed here: the post holds it */
	pipe(p);
	sfd = post("/srv/calls", p[1], OWRITE);
	close(sfd);
	close(p[1]);
	r = p[0];
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		fd = open("/srv/calls", ORDWR);
		if(fd < 0)
			exits("open");
		write(fd, "through a post", 14);
		exits(nil);
	}
	n = read(r, buf, sizeof buf - 1);
	buf[n > 0 ? n : 0] = 0;
	print("srv: the child wrote: %s; it ended: %s\n", buf, waitfor(pid));
	fd = open("/srv/calls", OREAD);
	fd2path(fd, buf, sizeof buf);
	print("srv: the post opened is the pipe: %s\n", buf);
	close(fd);

	print("srv: create it again: %d %r\n", create("/srv/calls", OWRITE, 0600));
	print("srv: a directory: %d %r\n", create("/srv/d", OREAD, DMDIR|0700));
	sfd = create("/srv/early", OWRITE, 0600);
	print("srv: open before anything is posted: %d %r\n", open("/srv/early", OREAD));
	print("srv: not a number: %ld %r\n", write(sfd, "x", 1));
	print("srv: a bad fd: %ld %r\n", write(sfd, "999", 3));
	snprint(num, sizeof num, "%d", sfd);
	print("srv: a post posted: %ld %r\n", write(sfd, num, strlen(num)));
	fd = open("/lib/motd", OREAD);
	snprint(num, sizeof num, "%d", fd);
	print("srv: posted: %ld\n", write(sfd, num, strlen(num)));
	print("srv: posted twice: %ld %r\n", write(sfd, num, strlen(num)));
	close(fd);
	close(sfd);
	print("srv: opened to write, posted to read: %d %r\n", open("/srv/early", OWRITE));
	fd = open("/srv/early", OREAD);
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	print("srv: opened to read: %s\n", n > 0 && strncmp(buf, "Torch", 5) == 0 ? "the motd" : "bad");
	remove("/srv/early");
	print("srv: removed: %d\n", exists("/srv/early"));

	/* a pipe's end, open both ways, posted read-only: the post's bits hold */
	pipe(p);
	sfd = create("/srv/ro", OWRITE, 0400);
	snprint(num, sizeof num, "%d", p[0]);
	write(sfd, num, strlen(num));
	close(sfd);
	print("srv: a 0400 post opened to write: %d %r\n", open("/srv/ro", OWRITE));
	fd = open("/srv/ro", OREAD);
	print("srv: and to read: %s\n", fd >= 0 ? "ok" : "refused");
	close(fd);
	remove("/srv/ro");
	close(p[0]);
	close(p[1]);

	pipe(p);
	sfd = post("/srv/rclose", p[0], ORDWR|ORCLOSE);
	print("srv: an ORCLOSE post: %d\n", exists("/srv/rclose"));
	close(sfd);
	print("srv: its descriptor closed: %d\n", exists("/srv/rclose"));
	close(p[0]);
	close(p[1]);

	/* the first post held the pipe's last writer: removed, its reader sees the end */
	remove("/srv/calls");
	n = read(r, buf, 1);
	close(r);
	print("srv: /srv/calls removed: %d; the pipe's reader reads %ld\n", exists("/srv/calls"), n);
}

void
main(int argc, char **argv)
{
	USED(argc);
	USED(argv);
	print("calls: files\n");
	files();
	print("calls: errors\n");
	errors();
	print("calls: processes\n");
	procs();
	print("calls: memory\n");
	memory();
	print("calls: pipes\n");
	pipes();
	fpu();
	print("calls: faults\n");
	faults();
	print("calls: proc\n");
	procdev();
	print("calls: env\n");
	env();
	print("calls: names\n");
	names();
	print("calls: srv\n");
	srv();
	print("calls: done\n");
	exits(nil);
}
