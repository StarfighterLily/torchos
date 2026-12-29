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
#ifdef __x86_64__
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
#endif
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
	 * Fifty children, each running hello, a round at a time: memory must
	 * come back to what it was. The first rounds may keep page tables for
	 * kernel stacks, as the kernel keeps them: with several CPUs a stack's
	 * address is used again only once 4 MB of them have been flushed
	 * (docs/kernel.md, "TLB maintenance"), so a page in two rounds till
	 * then. Two rounds the same, within eight, and none was lost.
	 */
	{
		long was, now;
		int i;

		was = freeafter();
		for(i = 0; i < 8 && (now = freeafter()) != was; i++)
			was = now;
		print("children leave nothing behind: %s\n", i < 8 ? "ok" : "bad");
	}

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
static _Alignas(4096) char cow[3*4096];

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

/* a process's state, as #p's status has it */
static char*
pstate(int pid)
{
	static char st[32];
	char name[64], *p, *q;
	long n;
	int fd;

	snprint(name, sizeof name, "#p/%d/status", pid);
	fd = open(name, OREAD);
	n = read(fd, st, sizeof st - 1);
	close(fd);
	st[n > 0 ? n : 0] = 0;
	p = strchr(st, ' ');
	if(p == nil)
		return "gone";
	q = strchr(++p, ' ');
	if(q != nil)
		*q = 0;
	return p;
}

/* wait (a while at most) for pid to be in state */
static char*
waitstate(int pid, char *state)
{
	for(int i = 0; i < 200 && strcmp(pstate(pid), state) != 0; i++)
		sleep(10);
	return pstate(pid);
}

static void
alarmed(void *u, char *note)
{
	USED(u);
	noted(strcmp(note, "alarm") == 0 ? NCONT : NDFLT);
}

static long counter;
static Lock counterlock;
static char *handed;		/* set by an RFMEM child, read by its parent */
static int word = 1;		/* in data */
static char bsschar;

/*
 * Shared memory (docs/kernel.md, "Segments"): segattach's segments, which
 * every child shares, RFMEM's data and BSS, copy-on-write among processes
 * sharing memory, rendezvous, semaphores, and libc's Lock on them.
 */
static void
shared(void)
{
	char *seg, *s2, *segs[25];
	long *sem, f0, c0, c1, limit;
	vlong t;
	int a[2], b[2], pid, pid2, local, n;
	Waitmsg *w;

	/* a shared segment: a child, with or without RFMEM, writes the same memory */
	seg = segattach(0, "shared", nil, 3*4096);
	print("segattach: %s\n", seg != nil && ((uintptr)seg & 4095) == 0 && (uintptr)seg < 0x700000000000UL ? "ok" : "bad");
	strcpy(seg, "parent");
	strcpy(seg + 2*4096, "third page");
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		if(strcmp(seg, "parent") != 0)
			exits("the child doesn't see the parent's write");
		strcpy(seg, "child");
		exits(nil);
	}
	print("a child writes in it: %s; the parent sees %s\n", waitfor(pid), seg);
	s2 = segattach(0, "shared", nil, 4096);
	print("a second goes below it: %s\n", s2 != nil && s2 + 4096 <= seg ? "ok" : "bad");
	print("segfree of part of a page: %d, kept: %s\n", segfree(seg + 2*4096 + 1, 4096), seg + 2*4096);
	print("segfree of the page: %d, reads zeros: %s\n", segfree(seg + 2*4096, 4096), seg[2*4096] == 0 ? "ok" : "bad");
	print("segdetach: %d", segdetach(s2));
	print("; again: %d %r\n", segdetach(s2));
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		*s2 = 1;
		exits("wrote a detached segment");
	}
	print("writing it after: %s\n", cut(waitfor(pid), "addr="));

	/* what segattach refuses */
	print("class nonesuch: %p %r\n", segattach(0, "nonesuch", nil, 4096));
	print("length 0: %p %r\n", segattach(0, "shared", nil, 0));
	print("an attribute: %p %r\n", segattach(1, "shared", nil, 4096));
	print("over the text: %p %r\n", segattach(0, "shared", (void*)0x400000, 4096));
	print("over the first: %p %r\n", segattach(0, "shared", seg + 4096, 4096));
	n = 0;
	for(int i = 0; i < 25; i++)
		if((segs[i] = segattach(0, "shared", nil, 4096)) != nil)
			n++;
	print("25 more: %d attached, then %r\n", n);
	for(int i = 0; i < 25; i++)
		if(segs[i] != nil)
			segdetach(segs[i]);

	/* commit: a segment is committed whole when attached and given back when detached */
	sysstat(&f0, &limit, &c0);
	s2 = segattach(0, "shared", nil, 100*4096);
	sysstat(&f0, &limit, &c1);
	print("100 pages attached commit 100: %s", c1 - c0 == 100 ? "ok" : "bad");
	segdetach(s2);
	sysstat(&f0, &limit, &c1);
	print("; detached, given back: %s\n", c1 == c0 ? "ok" : "bad");
	print("more than the limit: %p %r\n", segattach(0, "shared", nil, (limit - c0 + 16) * 4096));

	/* RFMEM: data, BSS and the heap are the child's too; its stack is its own */
	local = 1;
	word = 1;
	pid = rfork(RFPROC|RFMEM|RFFDG);
	if(pid == 0){
		word = 2;
		bsschar = 'b';
		local = 3;
		handed = malloc(64);
		strcpy(handed, "from the child's malloc");
		exits(nil);
	}
	print("RFMEM: %s; data %d, bss %c, its stack not ours %d, %s\n", waitfor(pid), word, bsschar, local,
		handed != nil ? handed : "nil");
	free(handed);
	pid = rfork(RFPROC|RFMEM|RFFDG);
	if(pid == 0){
		handed = sbrk(4096);
		strcpy(handed, "past the break");
		exits(nil);
	}
	print("the child's sbrk: %s %s\n", waitfor(pid), handed);

	/* a word of the heap taken away by an RFMEM child while we wait on it: the call fails, the kernel goes on */
	handed = sbrk(4096);
	*(long*)handed = 0;
	pid = rfork(RFPROC|RFMEM|RFFDG);
	if(pid == 0){
		sleep(50);
		exits(brk(handed) == 0 ? nil : "brk");
	}
	print("tsemacquire on a page an RFMEM child gives back: %d %r", tsemacquire((long*)handed, 300));
	print("; the child: %s\n", waitfor(pid));

	/* the shared break can't grow into a segment an RFMEM child attached */
	pipe(a);
	pid = rfork(RFPROC|RFMEM|RFFDG);
	if(pid == 0){
		s2 = segattach(0, "shared", handed + 8*4096, 4096);
		write(a[1], s2 != nil ? "y" : "n", 1);
		read(a[1], buf, 1);
		exits(nil);
	}
	read(a[0], buf, 1);
	print("the child attached above the break: %c; brk past it: %d %r\n", buf[0], brk(handed + 16*4096));
	write(a[0], "x", 1);
	waitfor(pid);
	close(a[0]);
	close(a[1]);

	/*
	 * Copy-on-write among processes sharing memory: an RFMEM child forks
	 * a copy (G), and then the parent writes. The parent had the page
	 * mapped writable, written after the child was made; unless G's fork
	 * made the parent forget that, the write reaches G's copy.
	 */
	pipe(a);
	pipe(b);
	pid = rfork(RFPROC|RFMEM|RFFDG);
	if(pid == 0){
		read(b[0], buf, 1);
		pid2 = rfork(RFPROC|RFFDG);
		if(pid2 == 0){
			read(b[0], buf, 1);
			exits(word == 1 ? nil : "the copy saw the parent's write");
		}
		write(a[1], "f", 1);
		s2 = waitfor(pid2);
		exits(strcmp(s2, "''") == 0 ? nil : s2);
	}
	word = 1;
	write(b[1], "c", 1);
	read(a[0], buf, 1);
	word = 2;
	write(b[1], "g", 1);
	print("copy-on-write beside RFMEM: %s; the parent's word %d\n", waitfor(pid), word);
	close(a[0]);
	close(a[1]);
	close(b[0]);
	close(b[1]);

	/* rendezvous: two processes swap values on a tag */
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		snprint(buf, sizeof buf, "got %ld", (long)rendezvous((void*)1, (void*)100));
		exits(buf);
	}
	print("rendezvous: waiting: %s; ", waitstate(pid, "Rendez"));
	print("the parent got %ld, the child %s\n", (long)rendezvous((void*)1, (void*)200), waitfor(pid));
	/* (process 1 hears no alarm: children wait to be interrupted) */
	for(int i = 0; i < 2; i++){
		pid = rfork(RFPROC|RFFDG|RFREND);
		if(pid == 0){
			notify(alarmed);
			alarm(300);
			snprint(buf, sizeof buf, "%ld %r", (long)rendezvous((void*)2, (void*)1));
			exits(buf);
		}
	}
	print("two groups don't meet:");
	for(int i = 0; i < 2; i++){
		w = wait();		/* in either order */
		print(" '%s'", w != nil ? w->msg : "wait failed");
		free(w);
	}
	print("\n");

	/* semaphores, on a word in the shared segment */
	sem = (long*)(seg + 4096);
	*sem = 0;
	print("semacquire of 0, not waiting: %d\n", semacquire(sem, 0));
	print("semrelease: %ld; semacquire: %d; now %ld\n", semrelease(sem, 1), semacquire(sem, 0), *sem);
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0)
		exits(semacquire(sem, 1) == 1 ? nil : "semacquire");
	print("a child waiting: %s; ", waitstate(pid, "Semacquire"));
	semrelease(sem, 1);
	print("released: %s, left %ld\n", waitfor(pid), *sem);
	t = nsec();
	n = tsemacquire(sem, 100);
	t = nsec() - t;
	print("tsemacquire for 100 ms: %d, waited %s\n", n, t >= 90000000 && t < 2000000000 ? "ok" : "bad");
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		notify(alarmed);
		alarm(100);
		snprint(buf, sizeof buf, "%d %r", semacquire(sem, 1));
		exits(buf);
	}
	print("semacquire interrupted: %s\n", waitfor(pid));
	print("unaligned: %d %r\n", semacquire((long*)(seg + 1), 0));
	print("in the text: %d %r\n", semacquire((long*)((uintptr)main & ~7UL), 0));	/* aligned: AArch64's functions may be only to 4 */
	print("semrelease of -1: %ld %r\n", semrelease(sem, -1));

	/* Lock: four RFMEM children add to one counter, each 2000 times */
	counter = 0;
	for(int i = 0; i < 4; i++){
		pid = rfork(RFPROC|RFMEM|RFFDG);
		if(pid == 0){
			for(int j = 0; j < 2000; j++){
				lock(&counterlock);
				n = counter;
				if(j % 100 == 0)
					sleep(0);	/* give up the CPU holding it */
				counter = n + 1;
				unlock(&counterlock);
			}
			exits(nil);
		}
	}
	for(int i = 0; i < 4; i++)
		free(wait());
	print("four processes counting under a Lock: %ld; canlock now %d, then %d\n", counter, canlock(&counterlock),
		canlock(&counterlock));
	unlock(&counterlock);
	segdetach(seg);
}

/* write a command to a #g segment's ctl: the write's count, or -1 */
static int
gsegctl(char *name, char *cmd)
{
	char path[64];
	int fd, n;

	snprint(path, sizeof path, "#g/%s/ctl", name);
	fd = open(path, OWRITE);
	if(fd < 0)
		return -1;
	n = write(fd, cmd, strlen(cmd));
	close(fd);
	return n;
}

/* a #g segment made with mkdir's permissions: 0, or -1 */
static int
gsegmake(char *name, int perm)
{
	char path[64];
	int fd;

	snprint(path, sizeof path, "#g/%s", name);
	fd = create(path, OREAD, DMDIR|perm);
	if(fd < 0)
		return -1;
	close(fd);
	return 0;
}

/*
 * #g, named shared memory (docs/files.md, "Devices"): a segment made and
 * given its memory through its files, attached by name by processes that
 * share nothing else, at the same address in each; data and the attached
 * memory the same bytes; what attaching by name refuses; a segment removed
 * while attached; commit; the limit on segments.
 */
static void
gseg(void)
{
	char *a, *b, path[64];
	long f0, limit, c0, c1;
	int fd, pid, n;
	Dir d;

	sysstat(&f0, &limit, &c0);
	print("gseg: a name nothing has: %p %r\n", segattach(0, "pool", nil, 0));
	print("made: %d; ", gsegmake("pool", 0777));
	print("no size yet: %p %r\n", segattach(0, "pool", nil, 0));
	n = gsegctl("pool", "size 12288\n");
	sysstat(&f0, &limit, &c1);
	print("sized: %d, three pages committed: %s\n", n, c1 - c0 == 3 ? "ok" : "bad");

	/* a child that shares no memory with us attaches it by name and writes in it; we attach it after */
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		a = segattach(0, "pool", nil, 0);
		if(a == nil)
			exits("segattach");
		*(char**)a = a;
		strcpy(a + 4096, "from the child");
		exits(nil);
	}
	print("a child attaches it by name: %s; ", waitfor(pid));
	a = segattach(0, "pool", nil, 0);
	print("so do we: %s, at the child's address: %s, reading %s\n",
		a != nil && (uintptr)a >= 0x700000000000UL ? "ok" : "bad", a != nil && *(char**)a == a ? "ok" : "bad",
		a != nil ? a + 4096 : "nothing");
	snprint(path, sizeof path, "/proc/%d/segment", getpid());
	fd = open(path, OREAD);
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	b = strstr(buf, "Shared");
	if(b != nil && strchr(b, '\n') != nil)
		*strchr(b, '\n') = 0;
	print("in /proc/n/segment: %s\n", b != nil ? b : "nothing");

	/* data: the same bytes, written and read at an offset, and read into the segment itself */
	fd = open("#g/pool/data", ORDWR);
	n = pread(fd, buf, 14, 4096);
	print("data reads %.*s; ", n > 0 ? n : 0, buf);
	pwrite(fd, "by data", 8, 2*4096);
	print("a write to data is in memory: %s\n", a + 2*4096);
	n = pread(fd, a + 2*4096 + 100, 8, 4096);
	print("data read into the segment itself: %d %s\n", n, a + 2*4096 + 100);
	print("reading at the end: %ld; ", pread(fd, buf, 10, 3*4096));
	print("writing there: %ld %r; ", pwrite(fd, "x", 1, 3*4096));
	print("across it: %ld %r\n", pwrite(fd, buf, 10, 3*4096 - 5));
	close(fd);

	/* what attaching by name refuses */
	print("attached twice: %p %r\n", segattach(0, "pool", nil, 0));
	print("at another address: %p %r\n", segattach(0, "pool", (void*)0x10000000, 0));
	print("longer than it is: %p %r\n", segattach(0, "pool", nil, 4*4096));
	print("an attribute: %p %r\n", segattach(1, "pool", nil, 0));
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		segdetach(a);
		snprint(path, sizeof path, "/proc/%d/ctl", getpid());
		fd = open(path, OWRITE);
		fprint(fd, "devmask -g");
		close(fd);
		n = snprint(buf, sizeof buf, "%p %r", segattach(0, "pool", nil, 0));
		snprint(buf + n, sizeof buf - n, ", a name nothing has: %p %r", segattach(0, "nonesuch", nil, 0));
		exits(buf);
	}
	print("with #g in the device mask: %s\n", waitfor(pid));
	gsegmake("ro", 0500);
	n = dirstat("#g/ro", &d);
	print("a segment made read-only: its mode %o; ", n == 0 ? d.mode & 0777 : 0);
	print("it can't be sized: %d %r\n", gsegctl("ro", "size 4096"));
	remove("#g/ro");

	/*
	 * Removed while attached: the memory stays, and its place is kept,
	 * until the last detaches; a new segment goes elsewhere meanwhile,
	 * and one made after may have the place.
	 */
	print("removed: %d; ", remove("#g/pool"));
	print("its memory still reads %s; ", a + 4096);
	print("the name: %p %r\n", segattach(0, "pool", nil, 0));
	gsegmake("pool", 0777);
	gsegctl("pool", "size 4096");
	sysstat(&f0, &limit, &c1);
	print("a new pool: committed 3+1: %s; ", c1 - c0 == 4 ? "ok" : "bad");
	b = segattach(0, "pool", nil, 0);
	print("attached beside the old: %s\n", b != nil && b >= a + 3*4096 ? "ok" : "bad");
	segdetach(a);
	sysstat(&f0, &limit, &c1);
	print("the old detached, its memory given back: %s; ", c1 - c0 == 1 ? "ok" : "bad");
	gsegmake("third", 0777);
	gsegctl("third", "size 4096");
	n = segattach(0, "third", nil, 0) == a;
	print("a third goes where the old was: %s, and is empty: %s\n", n ? "ok" : "bad",
		n && *(char**)a == nil ? "ok" : "bad");
	segdetach(a);
	segdetach(b);
	remove("#g/pool");
	remove("#g/third");
	sysstat(&f0, &limit, &c1);
	print("all gone, all given back: %s\n", c1 == c0 ? "ok" : "bad");

	/* commit, and the limit on segments */
	gsegmake("big", 0777);
	snprint(buf, sizeof buf, "size %ld", (limit - c0 + 16) * 4096);
	print("more than can be committed: %d %r; ", gsegctl("big", buf));
	fd = open("#g/big/ctl", OREAD);
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	print("ctl reads %.*s", n > 0 ? n : 0, buf);
	remove("#g/big");
	n = 0;
	for(int i = 0; i < 65; i++){
		snprint(path, sizeof path, "s%d", i);
		if(gsegmake(path, 0777) == 0)
			n++;
	}
	print("65 made: %d, then %r\n", n);
	for(int i = 0; i < 65; i++){
		snprint(path, sizeof path, "#g/s%d", i);
		remove(path);
	}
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

/*
 * The FP rounding mode, and a register programs here hardly use (xmm9,
 * v9), by architecture: round to nearest, toward zero, and down.
 */
enum {
#ifdef __x86_64__
	Rnear	= 0x1f80,	/* MXCSR, every exception masked */
	Rzero	= 0x7f80,
	Rdown	= 0x3f80,
	Rmask	= 0x7f80,
#else
	Rnear	= 0,		/* FPCR's RMode, bits 23:22 */
	Rzero	= 3<<22,
	Rdown	= 2<<22,
	Rmask	= 3<<22,
#endif
};

static void
setround(u32 v)
{
#ifdef __x86_64__
	__asm__ volatile("ldmxcsr %0" : : "m"(v));
#else
	__asm__ volatile("msr fpcr, %0" : : "r"((u64)v));
#endif
}

static u32
getround(void)
{
#ifdef __x86_64__
	u32 v;

	__asm__ volatile("stmxcsr %0" : "=m"(v));
	return v;
#else
	u64 v;

	__asm__ volatile("mrs %0, fpcr" : "=r"(v));
	return v;
#endif
}

static void
setreg9(u64 v)
{
#ifdef __x86_64__
	__asm__ volatile("movq %0, %%xmm9" : : "r"(v) : "xmm9");
#else
	__asm__ volatile("fmov d9, %0" : : "r"(v) : "v9");
#endif
}

static u64
getreg9(void)
{
	u64 v;

#ifdef __x86_64__
	__asm__ volatile("movq %%xmm9, %0" : "=r"(v));
#else
	__asm__ volatile("fmov %0, d9" : "=r"(v));
#endif
	return v;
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
		setround(Rzero);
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

/*
 * The same across a sleep: while this process waits, the child runs on its
 * CPU (or may, if there are several) with registers of its own.
 */
static void
fpusleep(void)
{
	u64 v;
	u32 csr;
	int pid;

	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		setreg9(1);
		for(int i = 0; i < 10; i++){
			harmonic(1000000, 3.0);
			sleep(0);
		}
		exits(nil);
	}
	setround(Rdown);
	setreg9(0x123456789abcdefUL);
	sleep(50);
	v = getreg9();
	csr = getround();
	setround(Rnear);
	print("its registers kept through a sleep: %s\n", v == 0x123456789abcdefUL && (csr & Rmask) == Rdown ? "ok" : "lost");
	waitfor(pid);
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
#ifdef __x86_64__
		else if(strcmp(what, "illegal") == 0)
			__asm__ volatile("ud2");
		else if(strcmp(what, "breakpoint") == 0)
			__asm__ volatile("int3");
		else if(strcmp(what, "bad call") == 0){
			register long rax __asm__("rax") = 999;
			__asm__ volatile("syscall" : "+r"(rax) : : "rcx", "r11", "memory");
		}
#else
		else if(strcmp(what, "illegal") == 0)
			__asm__ volatile("udf #0");
		else if(strcmp(what, "breakpoint") == 0)
			__asm__ volatile("brk #0");
		else if(strcmp(what, "bad call") == 0){
			register long x8 __asm__("x8") = 999;
			__asm__ volatile("svc #0" : : "r"(x8) : "x0", "memory");
		}
#endif
		else if(strcmp(what, "kernel") == 0)
			*(volatile char*)0xffffffff80000000UL = 0;
		else if(strcmp(what, "deep") == 0)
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
 * #d: this process's open files as /fd/N. Opening one is dup by name:
 * the same open file, so the same offset, nothing truncated, no more
 * allowed than it was opened for, and neither removed nor closed by exec
 * for the asking.
 */
static void
fddev(void)
{
	char name[32], a[8], b[8];
	int fd, nfd;
	long n;
	Dir d;

	/* process 1's namespace is the kernel's, without /fd */
	if(bind("#d", "/fd", MREPL) < 0)
		print("fd: bind #d: %r\n");
	fd = open("/lib/motd", OREAD);
	snprint(name, sizeof name, "/fd/%d", fd);
	read(fd, a, 4);
	nfd = open(name, OREAD);
	n = read(nfd, a, 4);
	pread(fd, b, 4, 4);
	print("fd: opened, it reads on from where the file was: %s\n", n == 4 && memcmp(a, b, 4) == 0 ? "ok" : "bad");
	close(nfd);
	print("fd: its stat: %d, mode %o\n", dirstat(name, &d), d.mode);
	print("fd: to write what was opened to read: %d %r\n", open(name, OWRITE));
	print("fd: both ways: %d %r\n", open(name, ORDWR));
	print("fd: to exec: %d %r\n", open(name, OEXEC));
	print("fd: created over: %d %r\n", create(name, OWRITE, 0666));
	print("fd: removed: %d %r\n", remove(name));
	print("fd: a new one: %d %r\n", create("/fd/x", OWRITE, 0666));
	close(fd);
	print("fd: closed: %d %r\n", open(name, OREAD));
	print("fd: none such: %d %r\n", open("/fd/00", OREAD));

	fd = create("/env/fd", OWRITE, 0666);
	snprint(name, sizeof name, "/fd/%d", fd);
	write(fd, "one ", 4);
	nfd = create(name, OWRITE|ORCLOSE, 0666);
	write(nfd, "two", 3);
	close(nfd);
	close(fd);
	fd = open("/env/fd", OREAD);
	n = read(fd, buf, sizeof buf - 1);
	buf[n > 0 ? n : 0] = 0;
	print("fd: created over and closed ORCLOSE, the file has: %s\n", buf);
	close(fd);
	remove("/env/fd");
	unmount(nil, "/fd");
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

/*
 * From #p's segment file for pid: the references to its segment of this
 * kind ("Text"...) and where it starts; 0 if it has none.
 */
static long
segref(int pid, char *kind, long *base)
{
	char name[64], sbuf[1024], *p;
	long n;
	int fd, k;

	snprint(name, sizeof name, "#p/%d/segment", pid);
	fd = open(name, OREAD);
	n = read(fd, sbuf, sizeof sbuf - 1);
	close(fd);
	sbuf[n > 0 ? n : 0] = 0;
	k = strlen(kind);
	for(p = sbuf; p != nil && *p != 0; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : nil){
		if(strncmp(p, kind, k) != 0 || p[k] != ' ')
			continue;
		p += 9;		/* the kind, padded to six, and R or a blank */
		*base = strtol(p, &p, 16);
		strtol(p, &p, 16);
		return strtol(p, nil, 10);
	}
	return 0;
}

/* /dev/sysstat's images line: how many */
static long
nimages(void)
{
	char *p;
	long n;
	int fd;

	fd = open("/dev/sysstat", OREAD);
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	p = strstr(buf, "images ");
	return p != nil ? atoi(p + 7) : -1;
}

/* is pid running a program of this name? */
static int
named(int pid, char *name)
{
	char file[64], st[64];
	long n;
	int fd, k;

	snprint(file, sizeof file, "#p/%d/status", pid);
	fd = open(file, OREAD);
	n = read(fd, st, sizeof st - 1);
	close(fd);
	st[n > 0 ? n : 0] = 0;
	k = strlen(name);
	return strncmp(st, name, k) == 0 && st[k] == ' ';
}

/*
 * A child running prog with fd as its standard input, waited for until
 * it's reading it. Its name first: while exec reads from a 9P server on a
 * pipe, it's in state Pipe too.
 */
static int
runon(int fd[2], char *prog)
{
	char *args[] = {prog, nil};
	int pid;

	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		dup(fd[0], 0);
		close(fd[0]);
		close(fd[1]);
		exec(prog, args);
		exits("exec");
	}
	for(int i = 0; i < 200 && !named(pid, strrchr(prog, '/') + 1); i++)
		sleep(10);
	waitstate(pid, "Pipe");
	return pid;
}

/* the ends of n children, whatever their order */
static void
waitn(int n)
{
	while(n-- > 0)
		await(buf, sizeof buf);
}

/* copy the file from to a new file to, executable */
static int
copy(char *from, char *to)
{
	int in, out;
	long n;

	in = open(from, OREAD);
	out = create(to, OWRITE, 0777);
	if(in < 0 || out < 0)
		return -1;
	while((n = read(in, buf, sizeof buf)) > 0)
		if(write(out, buf, n) != n)
			return -1;
	close(in);
	close(out);
	return n;
}

/*
 * The image cache (N4): processes running one program share its text, and
 * the cache keeps it when the last ends; a program written while it runs
 * gets a new image, and those running the old one keep theirs.
 */
static void
image(void)
{
	char *ramfs[] = {"ramfs", "-m", "/n", nil};
	int p[2], pid[3], ok, okd, okb;
	long base[3], b, n, n0, r0, r1, r2;

	pipe(p);
	for(int i = 0; i < 3; i++)
		pid[i] = runon(p, "/bin/rc");
	ok = okd = okb = 1;
	for(int i = 0; i < 3; i++){
		if(segref(pid[i], "Text", &base[i]) != 4 || base[i] != base[0])
			ok = 0;
		if(segref(pid[i], "Data", &b) != 1)
			okd = 0;
		if(segref(pid[i], "Bss", &b) != 1 || segref(pid[i], "Stack", &b) != 1)
			okb = 0;
	}
	print("image: three shells share one text, which the cache holds too: %s\n", ok ? "ok" : "bad");
	print("image: their data, BSS and stacks are their own: %s\n", okd && okb ? "ok" : "bad");
	close(p[0]);
	close(p[1]);
	waitn(3);
	n = nimages();
	pipe(p);
	pid[0] = runon(p, "/bin/rc");
	r0 = segref(pid[0], "Text", &b);
	print("image: the shells gone, rc stays cached: %s\n", r0 == 2 && nimages() == n ? "ok" : "bad");
	close(p[0]);
	close(p[1]);
	waitn(1);

	/* a program of its own in a ramfs, to write while it runs */
	pid[0] = rfork(RFPROC|RFFDG);
	if(pid[0] == 0){
		exec("/bin/ramfs", ramfs);
		exits("exec");
	}
	waitn(1);
	if(copy("/bin/cat", "/n/cat") < 0){
		print("image: copy cat to a ramfs: %r\n");
		unmount(nil, "/n");
		return;
	}
	n0 = nimages();
	pipe(p);
	pid[0] = runon(p, "/n/cat");
	pid[1] = runon(p, "/n/cat");
	print("image: a new program, run twice, is one image more: %s\n", nimages() == n0 + 1 ? "ok" : "bad");
	{
		int fd;
		char c;

		fd = open("/n/cat", ORDWR);
		pread(fd, &c, 1, 0);
		pwrite(fd, &c, 1, 0);
		close(fd);
	}
	pid[2] = runon(p, "/n/cat");
	r0 = segref(pid[0], "Text", &b);
	r1 = segref(pid[1], "Text", &b);
	r2 = segref(pid[2], "Text", &b);
	print("image: written, the next run is a new image: %s\n", r2 == 2 && nimages() == n0 + 2 ? "ok" : "bad");
	print("image: those running the old one keep it: %s\n", r0 == 3 && r1 == 3 ? "ok" : "bad");
	close(p[0]);
	close(p[1]);
	waitn(3);
	pipe(p);
	pid[0] = runon(p, "/n/cat");
	print("image: run again, the old one goes: %s\n", nimages() == n0 + 1 ? "ok" : "bad");
	close(p[0]);
	close(p[1]);
	waitn(1);

	/* a file that isn't a program: refused, and no image left of it */
	{
		char *args[] = {"bad", nil};
		int fd;

		fd = create("/n/bad", OWRITE, 0777);
		write(fd, "not a program, but long enough to be read as a header and more besides, so: junk junk junk", 90);
		close(fd);
		n = nimages();
		pid[0] = rfork(RFPROC|RFFDG);
		if(pid[0] == 0){
			char e[ERRMAX];

			exec("/n/bad", args);
			e[0] = 0;
			errstr(e, sizeof e);
			exits(e);
		}
		print("image: a file that isn't a program: %s; ", waitfor(pid[0]));
		print("no image left of it: %s\n", nimages() == n ? "ok" : "bad");
		remove("/n/bad");
	}
	remove("/n/cat");
	unmount(nil, "/n");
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
	print("calls: shared\n");
	shared();
	print("calls: gseg\n");
	gseg();
	print("calls: pipes\n");
	pipes();
	fpu();
	fpusleep();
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
	print("calls: fd\n");
	fddev();
	print("calls: image\n");
	image();
	print("calls: done\n");
	exits(nil);
}
