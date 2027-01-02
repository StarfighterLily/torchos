#include <u.h>
#include <libc.h>

/*
 * torture: tries to break the system (docs/build.md, "torture"; Flare's,
 * for the native kernel). Each test fills a table or reaches a limit, or
 * does what a careless or hostile program might, and checks that the call
 * that went past it failed cleanly with the right error, that nothing was
 * lost, and that the system still works after: a file opens, a pipe
 * carries, a child runs. A line starting BAD is a bug. What it prints is
 * the same on every run: no pids, times or addresses.
 *
 *	torture [all | procs | fds | pipes | notes | mem | smp | lines]...
 *
 * Tests that lower a limit do it in a child, since a limit is only ever
 * lowered. A child reports what went wrong by its status, which sub()
 * turns into a BAD line. Each section ends by running its leakiest test
 * twice and comparing free memory after each.
 */

static char *sect;
static int nbad;
static char buf[8192];
static char err[ERRMAX];
static int base;		/* processes when the test began */
static int quiet;		/* print only what's BAD */
void main(int, char**);

static void
bad(char *what, char *why)
{
	print("BAD %s: %s: %s\n", sect, what, why);
	nbad++;
}

static void
check(char *what, int ok)
{
	if(!ok)
		bad(what, "bad");
	else if(!quiet)
		print("%s: %s: ok\n", sect, what);
}

static void
expect(char *what, char *got, char *want)
{
	char why[ERRMAX+64];

	if(strcmp(got, want) == 0){
		if(!quiet)
			print("%s: %s: %s\n", sect, what, got[0] != 0 ? got : "ok");
		return;
	}
	snprint(why, sizeof why, "'%s', not '%s'", got, want);
	bad(what, why);
}

static void
expectn(char *what, long got, long want)
{
	char g[32], w[32];

	snprint(g, sizeof g, "%ld", got);
	snprint(w, sizeof w, "%ld", want);
	expect(what, g, w);
}

/* the last error, kept in err */
static char*
lasterr(void)
{
	snprint(err, sizeof err, "%r");
	return err;
}

static int
writefile(char *name, char *s)
{
	int fd;
	long n;

	if((fd = open(name, OWRITE)) < 0)
		return -1;
	n = write(fd, s, strlen(s));
	if(n < 0)
		lasterr();
	close(fd);
	if(n < 0){
		werrstr("%s", err);
		return -1;
	}
	return 0;
}

/* a file's text, ended by a 0, in b */
static long
readfile(char *name, char *b, long nb)
{
	int fd;
	long n;

	if((fd = open(name, OREAD)) < 0)
		return -1;
	n = read(fd, b, nb - 1);
	close(fd);
	b[n > 0 ? n : 0] = 0;
	return n;
}

static int
pctl(int pid, char *msg)
{
	char name[32];

	snprint(name, sizeof name, "/proc/%d/ctl", pid);
	return writefile(name, msg);
}

/* the second word of /proc/pid/status: its state */
static char*
pstate(int pid)
{
	static char st[64];
	char name[32], *f[5];

	snprint(name, sizeof name, "/proc/%d/status", pid);
	if(readfile(name, st, sizeof st) < 0 || tokenize(st, f, 5) < 2)
		return "gone";
	return f[1];
}

/* wait (2 s at most) for pid to be in state; what it is */
static char*
await_state(int pid, char *state)
{
	char *s;

	for(int i = 0; i < 100; i++){
		s = pstate(pid);
		if(strcmp(s, state) == 0)
			break;
		sleep(20);
	}
	return s;
}

/*
 * how many processes there are, by /proc's records, each its size (two
 * bytes, 9P's) and then itself. Not by dirread: the heap it needs for a
 * few hundred would be committed again by every child made after.
 */
static int
nprocs(void)
{
	static uchar d[8192];
	long k, i;
	int fd, n;

	if((fd = open("/proc", OREAD)) < 0)
		return -1;
	n = 0;
	while((k = read(fd, d, sizeof d)) > 0)
		for(i = 0; i + 2 <= k; i += 2 + (d[i] | d[i+1] << 8))
			n++;
	close(fd);
	return k < 0 ? -1 : n;
}

/* wait (5 s at most) for there to be n processes; how many there are */
static int
settle(int n)
{
	int k;

	for(int i = 0; i < 250; i++){
		if((k = nprocs()) == n)
			return k;
		sleep(20);
	}
	return nprocs();
}

static long
freepages(void)
{
	char *p;

	if(readfile("/dev/sysstat", buf, sizeof buf) < 0)
		return -1;
	p = strstr(buf, " free ");
	return p != nil ? strtol(p + 6, nil, 10) : -1;
}

/* every child's end, thrown away; how many */
static int
waitall(void)
{
	int n;

	for(n = 0; waitpid() >= 0; n++)
		;
	return n;
}

/* the status child pid ended with; other children's are thrown away */
static char*
waitfor(int pid)
{
	static char msg[ERRMAX];
	Waitmsg *w;

	while((w = wait()) != nil){
		if(w->pid == pid){
			snprint(msg, sizeof msg, "%s", w->msg);
			free(w);
			return msg;
		}
		free(w);
	}
	return "no such child";
}

static noreturn void
forever(void)
{
	for(;;)
		sleep(1000000);
}

static noreturn void
spin(void)
{
	for(volatile long i = 0;; i++)
		;
}

/* only 0, 1 and 2 open */
static void
closeall(void)
{
	for(int i = 3; i < 1024; i++)
		close(i);
}

/* f in a child; its BAD lines end it with the status "bad" */
static int
start(void (*f)(void))
{
	int pid;

	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		nbad = 0;
		f();
		exits(nbad ? "bad" : nil);
	}
	if(pid < 0)
		bad("fork", lasterr());
	return pid;
}

static void
sub(void (*f)(void))
{
	int pid;
	char *s;

	if((pid = start(f)) < 0)
		return;
	s = waitfor(pid);
	if(strcmp(s, "") != 0){
		if(strcmp(s, "bad") == 0)
			nbad++;		/* its BAD lines are printed */
		else
			bad("a test's child ended", s);
	}
}

/* a file opens, a pipe carries, a child runs */
static void
alive(void)
{
	int fd, p[2], pid, ok;

	ok = 1;
	fd = open("/lib/motd", OREAD);
	if(fd < 0 || read(fd, buf, 1) != 1)
		ok = 0;
	if(fd >= 0)
		close(fd);
	if(pipe(p) < 0)
		ok = 0;
	else{
		if(write(p[0], "x", 1) != 1 || read(p[1], buf, 1) != 1 || buf[0] != 'x')
			ok = 0;
		close(p[0]);
		close(p[1]);
	}
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0)
		exits("alive");
	if(pid < 0 || strcmp(waitfor(pid), "alive") != 0)
		ok = 0;
	check("after it, a file opens, a pipe carries and a child runs", ok);
}

/* f twice: the free memory after each must be the same */
static void
leak(char *what, void (*f)(void))
{
	long a, b;
	char w[128];

	quiet++;
	f();
	a = freepages();
	f();
	b = freepages();
	quiet--;
	snprint(w, sizeof w, "%s twice: the same memory free after each", what);
	check(w, a > 0 && a == b);
}

/*
 * Processes. Children made by fill() block reading a pipe until release()
 * closes its writing end (each closes its own copy as it starts).
 */
static int relfd = -1, blockfd = -1;

static int
fill(int max)
{
	int p[2], n, pid;

	if(relfd < 0){
		if(pipe(p) < 0){
			bad("pipe", lasterr());
			return -1;
		}
		relfd = p[0];
		blockfd = p[1];
	}
	strcpy(err, "no error");
	for(n = 0; n < max; n++){
		pid = rfork(RFPROC|RFFDG);
		if(pid == 0){
			close(relfd);
			read(blockfd, buf, 1);
			exits(nil);
		}
		if(pid < 0){
			lasterr();
			break;
		}
	}
	return n;
}

static int
release(void)
{
	close(relfd);
	close(blockfd);
	relfd = blockfd = -1;
	return waitall();
}

static void
plimit(void)
{
	int n;

	if(pctl(getpid(), "limit procs 16") < 0)
		bad("limit procs 16", lasterr());
	n = fill(100);
	snprint(buf, sizeof buf, "%d, then %s", n, err);
	expect("limit procs 16: children made", buf, "16, then limit procs 16 reached");
	n = fill(1);
	expect("and one more", n == 0 ? err : "made", "limit procs 16 reached");
	pctl(getpid(), "limit procs 17");
	expect("raising it to 17", lasterr(), "limit procs is 16: it can be lowered, not raised");
	expectn("children released and waited for", release(), 16);
	n = fill(100);
	snprint(buf, sizeof buf, "%d, then %s", n, err);
	expect("then made again", buf, "16, then limit procs 16 reached");
	release();
}

/* a tree within a tree: what the inner one makes counts in both */
static void
nested(void)
{
	int s[2], g, n;
	char res[ERRMAX];

	pctl(getpid(), "limit procs 8");
	fill(0);
	if(pipe(s) < 0){
		bad("pipe", lasterr());
		return;
	}
	g = rfork(RFPROC|RFFDG);
	if(g == 0){
		close(s[1]);
		pctl(getpid(), "limit procs 4");
		n = fill(10);
		fprint(s[0], "%d, then %s", n, err);
		close(s[0]);
		close(relfd);
		waitall();
		exits(nil);
	}
	close(s[0]);
	n = read(s[1], res, sizeof res - 1);
	res[n > 0 ? n : 0] = 0;
	close(s[1]);
	expect("limit procs 4 inside limit procs 8: the inner tree", res, "4, then limit procs 4 reached");
	n = fill(10);
	snprint(buf, sizeof buf, "%d more, then %s", n, err);
	expect("and the outer, holding the inner's 5", buf, "3 more, then limit procs 8 reached");
	release();
}

/* a limit set with children alive counts them, and the trees they made */
static void
adopted(void)
{
	int s[2], g, n;

	fill(0);
	if(pipe(s) < 0){
		bad("pipe", lasterr());
		return;
	}
	g = rfork(RFPROC|RFFDG);
	if(g == 0){
		close(s[1]);
		pctl(getpid(), "limit procs 4");
		fill(3);
		write(s[0], "x", 1);
		close(s[0]);
		close(relfd);
		waitall();
		exits(nil);
	}
	close(s[0]);
	read(s[1], buf, 1);
	close(s[1]);
	fill(2);
	if(pctl(getpid(), "limit procs 10") < 0)
		bad("limit procs 10", lasterr());
	n = fill(10);
	snprint(buf, sizeof buf, "%d more, then %s", n, err);
	expect("limit procs 10 set with 6 alive, 3 of them in a tree of their own", buf,
		"4 more, then limit procs 10 reached");
	release();
}

/* the ends of children nobody waits for are kept, up to 128 */
static void
unwaited(void)
{
	int n, pid;

	base = nprocs();
	for(int i = 0; i < 200; i++){
		pid = rfork(RFPROC|RFFDG);
		if(pid == 0)
			exits("z");
		if(pid < 0){
			bad("fork", lasterr());
			break;
		}
	}
	settle(base);
	n = waitall();
	snprint(buf, sizeof buf, "%d, then %r", n);
	expect("200 children ended before any wait: ends kept", buf, "128, then no living children");
}

static void
ctlfile(void)
{
	char name[32], *s;
	int me;

	me = getpid();
	snprint(name, sizeof name, "/proc/%d/ctl", me);
	readfile(name, buf, sizeof buf);
	for(s = buf; (s = strchr(s, '\n')) != nil; )
		*s = s[1] == 0 ? 0 : ';';
	expect("its ctl", buf, "pri 8;wired none;limit procs 1024;limit fds 1024;limit mem none;devmask -");
	readfile(name, buf, sizeof buf);
	check("written back as it reads", pctl(me, buf) == 0);
	pctl(me, "limit procs -1");
	expect("limit procs -1", lasterr(), "bad limit: limit procs -1");
	pctl(me, "limit procs many");
	expect("limit procs many", lasterr(), "bad limit: limit procs many");
	pctl(me, "limit mem lots");
	expect("limit mem lots", lasterr(), "bad limit: limit mem lots");
	pctl(me, "limit mem 4x");
	expect("limit mem 4x", lasterr(), "bad limit: limit mem 4x");
	pctl(me, "limit mem 99999999999999999999");
	expect("limit mem 99999999999999999999", lasterr(), "bad limit: limit mem 99999999999999999999");
	pctl(me, "limit cpu 3");
	expect("limit cpu 3", lasterr(), "bad limit: limit cpu 3");
	pctl(me, "pri 12");
	expect("pri 12", lasterr(), "bad priority: 12");
	pctl(me, "pri 2 3");
	expect("pri 2 3", lasterr(), "unknown control message: pri 2 3");
	pctl(me, "frobnicate");
	expect("frobnicate", lasterr(), "unknown control message: frobnicate");
}

static void
pri(void)
{
	char name[32];
	int pid;

	if(pctl(getpid(), "pri 4") < 0)
		bad("pri 4", lasterr());
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		snprint(name, sizeof name, "/proc/%d/ctl", getpid());
		readfile(name, buf, sizeof buf);
		exits(strncmp(buf, "pri 4\n", 6) == 0 ? nil : "not inherited");
	}
	expect("pri 4, and its child's", waitfor(pid), "");
}

static void
zombies(void)
{
	char seen[100];
	Waitmsg *w;
	int pid, n, ok;

	for(int i = 0; i < 100; i++){
		pid = rfork(RFPROC|RFFDG);
		if(pid == 0){
			snprint(buf, sizeof buf, "z%d", i);
			exits(buf);
		}
		if(pid < 0){
			bad("fork", lasterr());
			return;
		}
	}
	memset(seen, 0, sizeof seen);
	ok = 1;
	for(n = 0; (w = wait()) != nil; n++){
		if(w->msg[0] != 'z' || atoi(w->msg + 1) < 0 || atoi(w->msg + 1) >= 100 || seen[atoi(w->msg + 1)]++)
			ok = 0;
		free(w);
	}
	check("100 children ended unwaited, then each waited for once", ok && n == 100);
}

static void
orphans1(void)
{
	for(int i = 0; i < 20; i++)
		if(rfork(RFPROC|RFFDG) == 0){
			sleep(200);
			exits(nil);
		}
}

static void
orphans(void)
{
	base = nprocs();
	sub(orphans1);
	check("20 orphans end with nobody waiting, and are gone", settle(base) == base);
}

/* C, with A under it; A makes B1 (which makes D1) and B2, and ends */
static void
tree(void)
{
	int a;

	a = rfork(RFPROC|RFFDG);
	if(a == 0){
		if(rfork(RFPROC|RFFDG) == 0){
			if(rfork(RFPROC|RFFDG) == 0)
				forever();
			forever();
		}
		if(rfork(RFPROC|RFFDG) == 0)
			forever();
		exits(nil);
	}
	waitall();
	forever();
}

static void
killtree(void)
{
	int c;

	base = nprocs();
	if((c = start(tree)) < 0)
		return;
	expectn("a tree of 4, two of them orphans", settle(base + 4) - base, 4);
	pctl(c, "killtree");
	expect("killtree", waitfor(c), "kill");
	check("all of it gone", settle(base) == base);
}

/* each makes two and ends: orphans come and go, until the tree is full */
static void
bomb(void)
{
	int made, pid;

	made = 0;
	while(made < 2){
		pid = rfork(RFPROC|RFFDG|RFNOWAIT);
		if(pid == 0)
			made = 0;	/* a new one starts again */
		else if(pid < 0)
			sleep(1);
		else
			made++;
	}
	exits(nil);
}

static void
bombtree(void)
{
	pctl(getpid(), "limit procs 64");
	if(rfork(RFPROC|RFFDG|RFNOWAIT) == 0)
		bomb();
	forever();
}

static void
forkbomb(void)
{
	int c, n;

	base = nprocs();
	if((c = start(bombtree)) < 0)
		return;
	sleep(500);
	n = nprocs() - base;
	check("a fork bomb in limit procs 64 is held to it", n > 1 && n <= 65);
	alive();
	pctl(c, "killtree");
	expect("killtree", waitfor(c), "kill");
	check("all of it gone", settle(base) == base);
}

static void
everything(void)
{
	int n;

	base = nprocs();
	n = fill(2048);
	check("children until the first process's tree is full: more than 1000", n > 1000);
	expect("and then", err, "limit procs 1024 reached");
	/* on several CPUs they may end faster than they're waited for, and only 128 ends are kept */
	n = release();
	check("released, and waited for, and gone", n >= 128 && settle(base) == base);
}

static void
plimitsub(void)
{
	sub(plimit);
}

static void
procs(void)
{
	sect = "procs";
	ctlfile();
	sub(pri);
	sub(plimit);
	sub(nested);
	sub(adopted);
	zombies();
	unwaited();
	orphans();
	killtree();
	forkbomb();
	sub(everything);
	alive();
	leak("limit procs 16", plimitsub);
}

/*
 * Files. Each test runs in a child with only 0, 1 and 2 open, so the
 * numbers are the same however torture was started.
 */
static int
opens(char *name)
{
	int n;

	for(n = 0; open(name, OREAD) >= 0; n++)
		;
	lasterr();
	return n;
}

static void
flimit(void)
{
	int fd, p[2], n, ok, pid;

	closeall();
	n = opens("/dev/null");
	snprint(buf, sizeof buf, "%d, then %s", n, err);
	expect("opened until the table is full", buf, "1021, then limit fds 1024 reached");
	closeall();
	fd = open("/dev/null", OREAD);
	expectn("closed, the next open is", fd, 3);
	close(fd);

	if(pctl(getpid(), "limit fds 10") < 0)
		bad("limit fds 10", lasterr());
	n = opens("/dev/null");
	snprint(buf, sizeof buf, "%d, then %s", n, err);
	expect("limit fds 10: opened", buf, "7, then limit fds 10 reached");
	close(9);
	expectn("dup to 9", dup(0, 9), 9);
	dup(0, 10);
	expect("dup to 10", lasterr(), "limit fds 10 reached");
	dup(0, 1<<30);
	expect("dup to 1<<30", lasterr(), "limit fds 10 reached");
	dup(0, -2);
	expect("dup to -2", lasterr(), "fd out of range or not open");
	dup(500, -1);
	expect("dup of 500", lasterr(), "fd out of range or not open");
	close(9);
	ok = 1;
	for(int i = 0; i < 100; i++)
		if(pipe(p) >= 0)
			ok = 0;
	expect("pipe with one fd left", lasterr(), "limit fds 10 reached");
	fd = open("/dev/null", OREAD);
	check("100 of them, and the one left is still free", ok && fd == 9);
	close(fd);
	pctl(getpid(), "limit fds 11");
	expect("raising it to 11", lasterr(), "limit fds is 10: it can be lowered, not raised");
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		snprint(buf, sizeof buf, "/proc/%d/ctl", getpid());
		readfile(buf, buf, sizeof buf);
		if(strstr(buf, "limit fds 10\n") == nil)
			exits("not inherited");
		pctl(getpid(), "limit fds 5");
		exits(nil);
	}
	expect("a child has it, and lowers its own", waitfor(pid), "");
	snprint(buf, sizeof buf, "/proc/%d/ctl", getpid());
	readfile(buf, buf, sizeof buf);
	check("which leaves this one's", strstr(buf, "limit fds 10\n") != nil);
}

static void
badfds(void)
{
	closeall();
	close(-1);
	expect("close -1", lasterr(), "fd out of range or not open");
	close(1023);
	expect("close 1023", lasterr(), "fd out of range or not open");
	close(1<<30);
	expect("close 1<<30", lasterr(), "fd out of range or not open");
	read(500, buf, 1);
	expect("read 500", lasterr(), "fd out of range or not open");
	write(-5, buf, 1);
	expect("write -5", lasterr(), "fd out of range or not open");
	fd2path(9999, buf, sizeof buf);
	expect("fd2path 9999", lasterr(), "fd out of range or not open");
}

/* a fork copies a full table; the child's closing it leaves the parent's */
static void
forkfull(void)
{
	char a[128], b[128];
	int pid;

	closeall();
	opens("/dev/null");
	fd2path(1000, a, sizeof a);
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		fd2path(1000, b, sizeof b);
		if(strcmp(a, b) != 0)
			exits("not the same file");
		closeall();
		exits(nil);
	}
	expect("a fork with 1024 open: the child's copy", waitfor(pid), "");
	check("the parent's still open", read(1000, buf, 1) == 0 && read(1023, buf, 1) == 0);
	closeall();
}

/* channels to every kind of file there is, a thousand at once */
static void
kinds(void)
{
	char *names[] = {"/lib/motd", "/dev/null", "/proc", "/env", "/dev/sysstat"};
	char p[32];
	int n;

	closeall();
	snprint(p, sizeof p, "/proc/%d/status", getpid());
	n = 0;
	for(int i = 0; i < 1021; i++)
		if(open(i % 6 == 5 ? p : names[i % 6], OREAD) >= 0)
			n++;
	if(n != 1021)
		lasterr();
	closeall();
	check("a thousand files of six kinds, open at once", n == 1021);
}

static void
kindssub(void)
{
	sub(kinds);
}

static void
fds(void)
{
	sect = "fds";
	sub(flimit);
	sub(badfds);
	sub(forkfull);
	sub(kinds);
	alive();
	leak("a thousand files", kindssub);
}

/* Pipes */
static void
manypipes(void)
{
	int p[1024], n, ok;

	closeall();
	for(n = 0; n < 512 && pipe(p + 2*n) >= 0; n++)
		;
	snprint(buf, sizeof buf, "%d, then %s", n, lasterr());
	expect("pipes until the table is full", buf, "510, then limit fds 1024 reached");
	ok = 1;
	for(int i = 0; i < n; i++)
		if(fprint(p[2*i], "pipe %d", i) < 0)
			ok = 0;
	for(int i = n-1; i >= 0; i--){
		char want[32];
		long k;

		snprint(want, sizeof want, "pipe %d", i);
		k = read(p[2*i+1], buf, sizeof buf);
		if(k != (long)strlen(want) || memcmp(buf, want, k) != 0)
			ok = 0;
	}
	check("each carries its own", ok);
	closeall();
}

static void
manypipessub(void)
{
	sub(manypipes);
}

static u32
sum(u32 s, uchar *b, long n)
{
	for(long i = 0; i < n; i++)
		s = s*31 + b[i];
	return s;
}

/* a megabyte, written 997 bytes at a time and read 4093 */
static void
megabyte(void)
{
	int p[2], pid;
	long n, total;
	u32 s, want;

	pipe(p);
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		close(p[1]);
		for(long i = 0; i < 1024*1024; i += n){
			n = 1024*1024 - i;
			if(n > 997)
				n = 997;
			for(long j = 0; j < n; j++)
				buf[j] = (i + j) * 13 + ((i + j) >> 10);
			if(write(p[0], buf, n) != n)
				exits(lasterr());
		}
		exits(nil);
	}
	close(p[0]);
	total = 0;
	s = 0;
	while((n = read(p[1], buf, 4093)) > 0){
		s = sum(s, (uchar*)buf, n);
		total += n;
	}
	close(p[1]);
	want = 0;
	for(long i = 0; i < 1024*1024; i++){
		uchar c = i * 13 + (i >> 10);
		want = want*31 + c;
	}
	expect("a megabyte through, written in 997s", waitfor(pid), "");
	snprint(buf, sizeof buf, "%ld bytes, %s", total, s == want ? "the same" : "different");
	expect("read in 4093s", buf, "1048576 bytes, the same");
}

static char note[ERRMAX];

static void
keep(void *u, char *n)
{
	USED(u);
	snprint(note, sizeof note, "%s", n);
	noted(NCONT);
}

static void
noreader(void)
{
	int p[2];

	pipe(p);
	close(p[1]);
	notify(keep);
	if(write(p[0], "x", 1) >= 0)
		exits("it wrote");
	lasterr();
	snprint(buf, sizeof buf, "%s; %s", note, err);
	exits(buf);
}

static void
nowriter(void)
{
	int p[2];

	pipe(p);
	close(p[0]);
	exits(read(p[1], buf, 1) == 0 ? nil : "not the end");
}

/* the writer waits on a full pipe; its reader goes */
static void
fullthenclosed(void)
{
	int p[2], pid;

	pipe(p);
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		close(p[1]);
		for(;;)
			write(p[0], buf, sizeof buf);
	}
	close(p[0]);
	expect("a writer on a full pipe", await_state(pid, "Pipe"), "Pipe");
	close(p[1]);
	expect("when its reader closes", waitfor(pid), "sys: write on closed pipe");
}

/* the writer waits on a full pipe, and an alarm interrupts it */
static void
interrupted(void)
{
	int p[2], pid;
	long n, total;

	pipe(p);
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		long nbig = 256*1024;
		char *big = mallocz(nbig, 1);

		close(p[1]);
		notify(keep);
		alarm(200);
		if(big == nil)
			exits("no memory");
		if(write(p[0], big, nbig) >= 0)
			exits("it wrote");
		exits(lasterr());
	}
	close(p[0]);
	expect("a writer on a full pipe, after an alarm", waitfor(pid), "interrupted");
	total = 0;
	while((n = read(p[1], buf, sizeof buf)) > 0)
		total += n;
	close(p[1]);
	expectn("what it wrote before is there to read", total, 64*1024);
}

/* twenty writers, one reader: every byte arrives */
static void
writers(void)
{
	int p[2], pid, count[20], ok;
	long n, total;

	pipe(p);
	for(int i = 0; i < 20; i++){
		pid = rfork(RFPROC|RFFDG);
		if(pid == 0){
			close(p[1]);
			memset(buf, 'A' + i, 500);
			for(int j = 0; j < 100; j++)
				if(write(p[0], buf, 500) != 500)
					exits(lasterr());
			exits(nil);
		}
	}
	close(p[0]);
	memset(count, 0, sizeof count);
	total = 0;
	ok = 1;
	while((n = read(p[1], buf, sizeof buf)) > 0){
		for(long i = 0; i < n; i++){
			if(buf[i] < 'A' || buf[i] >= 'A' + 20)
				ok = 0;
			else
				count[buf[i] - 'A']++;
		}
		total += n;
	}
	close(p[1]);
	for(int i = 0; i < 20; i++)
		if(count[i] != 50000)
			ok = 0;
	check("20 writers and a reader: a million bytes, 50,000 from each", ok && total == 1000000 && waitall() == 20);
}

static void
pipes(void)
{
	int pid;

	sect = "pipes";
	sub(manypipes);
	megabyte();
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0)
		noreader();
	expect("a write with no reader: the note and the error", waitfor(pid),
		"sys: write on closed pipe; i/o on hungup channel");
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0)
		nowriter();
	expect("a read with no writer: the end of the file", waitfor(pid), "");
	fullthenclosed();
	interrupted();
	writers();
	alive();
	leak("510 pipes", manypipessub);
}

/* Notes */
static void
spinner(void *u, char *n)
{
	USED(u);
	USED(n);
	spin();
}

static void
flood(void)
{
	int pid, n;

	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		notify(spinner);
		forever();
	}
	await_state(pid, "Sleep");
	postnote(PNPROC, pid, "first");
	sleep(100);
	for(n = 0; n < 40 && postnote(PNPROC, pid, "more") == 0; n++)
		;
	snprint(buf, sizeof buf, "%d, then %s", n, lasterr());
	expect("notes posted to one busy in its handler", buf, "32, then note not posted");
	pctl(pid, "kill");
	expect("and kill, with its queue full", waitfor(pid), "kill");
}

static int nseen, inorder;

static void
counter(void *u, char *n)
{
	USED(u);
	if(strcmp(n, "stop") == 0){
		snprint(buf, sizeof buf, "%d %s", nseen, inorder ? "in order" : "out of order");
		exits(buf);
	}
	if(n[0] != 'n' || atoi(n + 1) != nseen)
		inorder = 0;
	nseen++;
	noted(NCONT);
}

static void
inturn(void)
{
	int pid;
	char n[16];

	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		nseen = 0;
		inorder = 1;
		notify(counter);
		forever();
	}
	await_state(pid, "Sleep");
	for(int i = 0; i < 20; i++){
		snprint(n, sizeof n, "n%d", i);
		if(postnote(PNPROC, pid, n) < 0)
			bad("postnote", lasterr());
	}
	postnote(PNPROC, pid, "stop");
	expect("20 notes as fast as they go, then stop", waitfor(pid), "20 in order");
}

static volatile int hungup;

static void
onhangup(void *u, char *n)
{
	USED(u);
	if(strcmp(n, "hangup") == 0){
		hungup = 1;
		noted(NCONT);
	}
	noted(NDFLT);
}

/*
 * The children are made before the handler is set, so none of them can
 * catch the hangup in the moment before it would have cleared the one it
 * inherited (and live on, with group1 waiting for it); the write says the
 * handler is set, so the hangup can't come before it either.
 */
static void
group1(int ready)
{
	Waitmsg *w;
	int n;

	for(int i = 0; i < 10; i++)
		if(rfork(RFPROC|RFFDG) == 0)
			forever();
	notify(onhangup);
	if(write(ready, "x", 1) != 1)
		exits("ready");
	close(ready);
	while(!hungup)
		sleep(1000);
	n = 0;
	while((w = wait()) != nil){
		if(strcmp(w->msg, "hangup") == 0)
			n++;
		free(w);
	}
	snprint(buf, sizeof buf, "%d", n);
	exits(buf);
}

static void
groups(void)
{
	int pid, p[2];
	char c;

	base = nprocs();
	if(pipe(p) < 0){
		bad("pipe", lasterr());
		return;
	}
	pid = rfork(RFPROC|RFFDG|RFNOTEG);
	if(pid == 0){
		close(p[0]);
		group1(p[1]);
	}
	close(p[1]);
	if(read(p[0], &c, 1) != 1)
		bad("a group of 11 made", "it never said it was ready");
	close(p[0]);
	settle(base + 11);
	postnote(PNGROUP, pid, "hangup");
	expect("hangup to a group of 11: the 10 that don't catch it end", waitfor(pid), "10");

	pid = rfork(RFPROC|RFFDG|RFNOTEG);
	if(pid == 0){
		for(int i = 0; i < 10; i++)
			if(rfork(RFPROC|RFFDG) == 0)
				forever();
		forever();
	}
	expectn("a group of 11", settle(base + 11) - base, 11);
	pctl(pid, "killgrp");
	expect("killgrp", waitfor(pid), "kill");
	check("all of it gone", settle(base) == base);
}

static void
napper(void *u, char *n)
{
	USED(u);
	USED(n);
	forever();
}

static void
asleep(void)
{
	forever();
}

static void
pipereader(void)
{
	int p[2];

	pipe(p);
	read(p[0], buf, 1);
}

static void
pipewriter(void)
{
	int p[2];

	pipe(p);
	for(;;)
		write(p[0], buf, sizeof buf);
}

static void
awaiter(void)
{
	if(rfork(RFPROC|RFFDG) == 0)
		forever();
	waitall();
}

static void
spinning(void)
{
	spin();
}

static void
inhandler(void)
{
	notify(spinner);
	postnote(PNPROC, getpid(), "go");
	forever();
}

static void
asleepinhandler(void)
{
	notify(napper);
	postnote(PNPROC, getpid(), "go");
	forever();
}

/* kill, whatever it's doing; killtree, so that what it made goes too */
static void
killin(char *what, void (*f)(void), char *state)
{
	char w[128];
	int pid;

	base = nprocs();
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		f();
		exits("it returned");
	}
	if(state != nil){
		snprint(w, sizeof w, "%s, it is in", what);
		expect(w, await_state(pid, state), state);
	}else
		sleep(100);
	pctl(pid, "killtree");
	snprint(w, sizeof w, "killed %s", what);
	expect(w, waitfor(pid), "kill");
	if(settle(base) != base)
		bad(w, "something it made is still there");
}

static int nalarm;

static void
alarmed(void *u, char *n)
{
	USED(u);
	if(strcmp(n, "alarm") == 0){
		nalarm++;
		noted(NCONT);
	}
	noted(NDFLT);
}

static void
alarms(void)
{
	notify(alarmed);
	for(int i = 0; i < 50; i++){
		alarm(1);
		sleep(20);
	}
	snprint(buf, sizeof buf, "%d", nalarm);
	exits(buf);
}

static int notelen;

static void
measure(void *u, char *n)
{
	USED(u);
	notelen = strlen(n);
	noted(NCONT);
}

static void
longnotes(void)
{
	int pid, fd;
	char name[32];

	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		notelen = -1;
		notify(measure);
		while(notelen < 0)
			sleep(1000);
		snprint(buf, sizeof buf, "%d", notelen);
		exits(buf);
	}
	await_state(pid, "Sleep");
	memset(buf, 'a', 300);
	snprint(name, sizeof name, "/proc/%d/note", pid);
	fd = open(name, OWRITE);
	write(fd, buf, 300);
	expect("a note of 300 bytes", lasterr(), "write too long for a control file");
	write(fd, buf, 200);
	close(fd);
	expect("and of 200: what the handler gets of it", waitfor(pid), "127");
}

static void
goneproc(void)
{
	int pid, fd, p[2];
	char name[32];

	pipe(p);
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		close(p[0]);
		read(p[1], buf, 1);
		exits(nil);
	}
	close(p[1]);
	snprint(name, sizeof name, "/proc/%d/note", pid);
	fd = open(name, OWRITE);
	close(p[0]);
	waitfor(pid);
	write(fd, "hangup", 6);
	expect("a note to one that ended since its note was opened", lasterr(), "process does not exist");
	close(fd);
	postnote(PNPROC, 999999, "hangup");
	expect("a note to a pid that never was", lasterr(), "file does not exist");
}

static void
toinit(void)
{
	int ok;

	ok = postnote(PNPROC, 1, "hangup") == 0;
	ok &= pctl(1, "kill") == 0;
	ok &= postnote(PNPROC, 1, "sys: trap: not really") == 0;
	/* its handler runs first: a while, on a slow machine (AArch64's emulated here) */
	for(int i = 0; i < 20 && strcmp(pstate(1), "Await") != 0; i++)
		sleep(100);
	ok &= strcmp(pstate(1), "Await") == 0;
	check("hangup, kill and a sys: note to process 1: it waits on", ok);
}

static void
notes(void)
{
	int pid;

	sect = "notes";
	flood();
	inturn();
	groups();
	killin("asleep", asleep, "Sleep");
	killin("reading an empty pipe", pipereader, "Pipe");
	killin("writing a full pipe", pipewriter, "Pipe");
	killin("waiting for its child", awaiter, "Await");
	killin("spinning", spinning, nil);
	killin("spinning in its note handler", inhandler, nil);
	killin("asleep in its note handler", asleepinhandler, "Sleep");
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0)
		alarms();
	expect("50 alarms, each caught", waitfor(pid), "50");
	longnotes();
	goneproc();
	toinit();
	alive();
	leak("notes and kills", flood);
}

/*
 * Memory (docs/kernel.md, "Commit"). Commit, not free frames, is what
 * runs out: once everything that can be committed is, and touched, new
 * processes and pipes are refused, and every process already running can
 * still write on each page it shares, since its copy was committed when it
 * was made.
 */
extern char end[];

/* the commit limit and what's committed, from /dev/sysstat; -1 if it can't be read */
static long
commitleft(void)
{
	char *p, *q;

	if(readfile("/dev/sysstat", buf, sizeof buf) < 0)
		return -1;
	p = strstr(buf, "commit limit ");
	q = strstr(buf, " committed ");
	if(p == nil || q == nil)
		return -1;
	return strtol(p + 13, nil, 10) - strtol(q + 11, nil, 10);
}

/* how many images the cache holds, from /dev/sysstat */
static long
images(void)
{
	char *p;

	if(readfile("/dev/sysstat", buf, sizeof buf) < 0)
		return -1;
	p = strstr(buf, "images ");
	return p != nil ? strtol(p + 7, nil, 10) : -1;
}

/* hello, run and ended, quietly: the cache keeps its image, which no process runs */
static void
hello(void)
{
	char *args[] = {"hello", nil};
	int pid;

	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		close(1);
		open("/dev/null", OWRITE);
		exec("/bin/hello", args);
		exits("exec");
	}
	if(pid > 0)
		waitfor(pid);
}

enum {
	Shared	= 4*1024*1024,		/* what the early child shares with the filler */
};

/*
 * child's end, by await rather than wait, which would malloc with no
 * memory to be had; "" for success
 */
static char*
reaped(int child)
{
	static char msg[ERRMAX+64];
	char *s;
	int n;

	while((n = await(msg, sizeof msg - 1)) >= 0){
		msg[n] = 0;
		if(atoi(msg) != child)
			continue;
		s = msg;
		for(int f = 0; f < 4; f++){	/* pid utime stime realtime */
			while(*s != ' ' && *s != 0)
				s++;
			while(*s == ' ')
				s++;
		}
		if(s[0] == '\'' && s[1] == '\'')
			return "";
		return s;
	}
	return "no such child";
}

static void
memfill(void)
{
	char *top, *fill;
	long left, ok, nimg;
	int p[2], q[2], pid, child, fd;

	top = sbrk(Shared);
	if(top == (char*)-1){
		bad("sbrk 4 MB", lasterr());
		return;
	}
	memset(top, 'a', Shared);
	if(pipe(p) < 0){
		bad("pipe", lasterr());
		return;
	}
	child = rfork(RFPROC|RFFDG);
	if(child == 0){
		/* its 4 MB are shared with the parent until it writes, after the parent has filled memory */
		close(p[1]);
		read(p[0], buf, 1);
		memset(top, 'b', Shared);
		for(long i = 0; i < Shared; i += 4096)
			if(top[i] != 'b')
				exits("its write didn't stay");
		exits(nil);
	}
	close(p[0]);
	if(child < 0){
		bad("fork", lasterr());
		return;
	}

	/* everything left, committed and touched; what the image cache can give back counts as left */
	hello();
	nimg = images();
	left = commitleft();
	fill = left > 0 ? sbrk(left*4096) : (char*)-1;
	check("all that's left can be committed", fill != (char*)-1);
	if(fill == (char*)-1)
		return;
	expect("then a page more", sbrk(4096) == (char*)-1 ? lasterr() : "given", "out of memory");
	memset(fill, 'f', left*4096);
	expectn("committed: everything", commitleft(), 0);
	check("the image cache gave up what no process runs", images() < nimg);
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0)
		exits(nil);
	expect("a process can't be made", pid < 0 ? lasterr() : "made", "out of memory");
	expect("a pipe can't be made", pipe(q) < 0 ? lasterr() : "made", "out of memory");
	fd = open("/lib/motd", OREAD);
	check("a file opens", fd >= 0 && read(fd, buf, 1) == 1);
	close(fd);

	/* the child still copies every page it shared; so does this side, writing on its own */
	write(p[1], "x", 1);
	close(p[1]);
	expect("the process made before writes on all it shared", reaped(child), "");
	memset(top, 'c', Shared);
	ok = 1;
	for(long i = 0; i < left*4096; i += 4096)
		if(fill[i] != 'f')
			ok = 0;
	check("and what filled memory is still there", ok);

	brk(fill);
	check("brk back, the child gone: more than that can be committed again", commitleft() > left);
}

static void
memfillsub(void)
{
	sub(memfill);
}

/*
 * limit mem: what a process tree commits (docs/kernel.md, "Limits"): its
 * segments, and its descendants', but not the image cache's text. Each
 * test runs in a child, since a limit is only ever lowered.
 */
enum {
	Step	= 64*1024,
};

/* the heap grown by Steps, up to max bytes, until it fails: how far it got, err saying why it stopped */
static long
grow(long max)
{
	long n;

	strcpy(err, "no error");
	for(n = 0; n < max; n += Step)
		if(sbrk(Step) == (char*)-1){
			lasterr();
			break;
		}
	return n;
}

/* ctl's limit mem line, in buf */
static char*
memline(void)
{
	char name[32], *p, *e;

	snprint(name, sizeof name, "/proc/%d/ctl", getpid());
	readfile(name, buf, sizeof buf);
	if((p = strstr(buf, "limit mem ")) == nil)
		return "none there";
	if((e = strchr(p, '\n')) != nil)
		*e = 0;
	return p;
}

static void
mlimit(void)
{
	char *before, *seg;
	long n;

	before = sbrk(0);
	if(pctl(getpid(), "limit mem 4m") < 0)
		bad("limit mem 4m", lasterr());
	expect("limit mem 4m: ctl reads", memline(), "limit mem 4194304");
	check("written back as it reads", pctl(getpid(), memline()) == 0);
	n = 0;
	for(int i = 0; i < 8; i++){
		if((seg = segattach(0, "shared", nil, 1024*1024)) == nil || segdetach(seg) < 0)
			break;
		n++;
	}
	expectn("a 1 MB shared segment attached and detached, each time given back", n, 8);
	n = grow(8*1024*1024);
	check("the heap grows, by less than 4 MB, what it already had counted", n > 0 && n < 4*1024*1024);
	expect("then", err, "limit mem 4194304 reached");
	expect("a process can't be made", rfork(RFPROC|RFFDG) < 0 ? lasterr() : "made", "limit mem 4194304 reached");
	expect("nor a shared segment", segattach(0, "shared", nil, 1024*1024) == nil ? lasterr() : "attached",
		"limit mem 4194304 reached");
	pctl(getpid(), "limit mem 5m");
	expect("raising it to 5m", lasterr(), "limit mem is 4194304: it can be lowered, not raised");
	pctl(getpid(), "limit mem none");
	expect("or to none", lasterr(), "limit mem is 4194304: it can be lowered, not raised");
	brk(before);
	check("brk back: the same again", grow(8*1024*1024) == n);
	brk(before);
	check("limit mem 4096k, the same, taken", pctl(getpid(), "limit mem 4096k") == 0);
	grow(8*1024*1024);
	check("limit mem 1m, below what it holds, taken", pctl(getpid(), "limit mem 1m") == 0);
	check("brk to where the heap ends", brk(sbrk(0)) == 0);
	expect("but a page more", sbrk(4096) == (char*)-1 ? lasterr() : "given", "limit mem 1048576 reached");
	brk(before);
	alive();
}

/* a child's memory counts in its parent's tree, and a tree inside one counts in both */
static void
mnested(void)
{
	int s[2], c, n;
	long used;
	char res[ERRMAX];

	if(pctl(getpid(), "limit mem 8m") < 0)
		bad("limit mem 8m", lasterr());
	if(pipe(s) < 0){
		bad("pipe", lasterr());
		return;
	}
	c = rfork(RFPROC|RFFDG);
	if(c == 0){
		close(s[1]);
		pctl(getpid(), "limit mem 2m");
		used = grow(8*1024*1024);
		fprint(s[0], "%s, %s", used > 0 && used < 2*1024*1024 ? "less than 2 MB" : "bad", err);
		read(s[0], res, 1);	/* holding what it has until the pipe closes */
		exits(nil);
	}
	close(s[0]);
	n = read(s[1], res, sizeof res - 1);
	res[n > 0 ? n : 0] = 0;
	expect("limit mem 2m inside limit mem 8m: the inner tree grows", res, "less than 2 MB, limit mem 2097152 reached");
	used = grow(8*1024*1024);
	check("and the outer, holding the inner's 2 MB, less than 6 MB", used > 0 && used < 6*1024*1024);
	expect("then", err, "limit mem 8388608 reached");
	close(s[1]);
	waitfor(c);
	check("the inner tree gone: more than 1 MB more", grow(8*1024*1024) > 1024*1024);
}

/*
 * A limit set with children alive counts what they hold, and what they
 * make after; own, a child with a tree of its own (limit procs), which
 * moves inside with what it counts.
 */
static void
madopted1(int own)
{
	int s[2], c;
	long used;

	if(pipe(s) < 0){
		bad("pipe", lasterr());
		return;
	}
	c = rfork(RFPROC|RFFDG);
	if(c == 0){
		close(s[1]);
		if(own && pctl(getpid(), "limit procs 512") < 0)
			exits("limit procs");
		if(sbrk(3*1024*1024) == (char*)-1)
			exits("sbrk");
		write(s[0], "x", 1);
		read(s[0], buf, 1);
		exits(nil);
	}
	close(s[0]);
	read(s[1], buf, 1);
	if(pctl(getpid(), "limit mem 4m") < 0)
		bad("limit mem 4m", lasterr());
	used = grow(8*1024*1024);
	check(own ? "limit mem 4m set with a child holding 3 MB in a tree of its own: less than 1 MB more" :
		"limit mem 4m set with a child holding 3 MB: less than 1 MB more", used < 1024*1024);
	expect("then", err, "limit mem 4194304 reached");
	close(s[1]);
	expect("the child", waitfor(c), "");
	check("the child gone, more than 2 MB", grow(8*1024*1024) > 2*1024*1024);
}

static void
madopted(void)
{
	madopted1(0);
}

static void
madoptedown(void)
{
	madopted1(1);
}

/*
 * Two processes, neither descended from the other: S, in a tree of its own,
 * sizes a #g segment, which P attaches before it lowers its limit procs to
 * 1. S's tree stays outside P's: it still has three children at once.
 */
static void
moutsider(void)
{
	char name[64], ctl[80];
	int a[2], b[2], s, p, n;

	snprint(name, sizeof name, "torture%d", getpid());
	if(pipe(a) < 0 || pipe(b) < 0){
		bad("pipe", lasterr());
		return;
	}
	s = rfork(RFPROC|RFFDG);
	if(s == 0){
		close(a[1]);
		snprint(ctl, sizeof ctl, "/n/seg/%s/ctl", name);
		snprint(buf, sizeof buf, "/n/seg/%s", name);
		if(pctl(getpid(), "limit procs 100") < 0 || (n = create(buf, OREAD, DMDIR|0777)) < 0)
			exits(lasterr());
		close(n);
		if(writefile(ctl, "size 1048576") < 0)
			exits(lasterr());
		write(a[0], "x", 1);
		read(a[0], buf, 1);
		n = fill(3);	/* alive at once */
		release();
		if(n < 3)
			exits(err);
		exits(nil);
	}
	close(a[0]);
	read(a[1], buf, 1);
	p = rfork(RFPROC|RFFDG);
	if(p == 0){
		close(b[1]);
		if(segattach(0, name, nil, 0) == nil)
			exits(lasterr());
		if(pctl(getpid(), "limit procs 1") < 0)
			exits(lasterr());
		write(b[0], "x", 1);
		read(b[0], buf, 1);
		exits(nil);
	}
	close(b[0]);
	read(b[1], buf, 1);
	write(a[1], "x", 1);
	expect("a #g segment's maker, outside the tree of one that attached it and set limit procs 1: has 3 children",
		waitfor(s), "");
	close(b[1]);
	expect("and the one that attached it", waitfor(p), "");
	snprint(buf, sizeof buf, "/n/seg/%s", name);
	remove(buf);
}

/* deep enough to want a stack past what limit mem allows: 4 KB a call, up to 4 GB */
static volatile int deepest = 1<<20;

static int
recurse(int n)
{
	volatile char frame[4096];

	if(n >= deepest)
		return 0;
	frame[0] = n;
	return recurse(n + 1) + frame[0];
}

/* a stack can't grow past the limit: the note ends the process */
static void
mstack(void)
{
	int c;

	c = rfork(RFPROC|RFFDG);
	if(c == 0){
		pctl(getpid(), "limit mem 1m");
		recurse(0);
		exits("returned");
	}
	expect("a stack recursing in limit mem 1m", waitfor(c), "sys: limit mem reached: stack");
}

/* a program runs in a small tree: the image cache's text isn't counted in it */
static void
mexec(void)
{
	char *args[] = {"hello", nil};
	int c;

	c = rfork(RFPROC|RFFDG);
	if(c == 0){
		close(1);
		open("/dev/null", OWRITE);
		pctl(getpid(), "limit mem 1m");
		exec("/bin/hello", args);
		exits(lasterr());
	}
	expect("a program runs in limit mem 1m", waitfor(c), "");
}

static void
mlimitsub(void)
{
	sub(mlimit);
}

static void
mem(void)
{
	sect = "mem";
	sub(memfill);
	alive();
	leak("filling memory", memfillsub);
	sub(mlimit);
	sub(mnested);
	sub(madopted);
	sub(madoptedown);
	sub(moutsider);
	sub(mstack);
	sub(mexec);
	alive();
	leak("limit mem 4m", mlimitsub);
}

/*
 * smp: processes on several CPUs at once, at what one sharing memory, the
 * kernel or a frame with another could get wrong: a lock, a semaphore, a
 * meeting, a pipe's bytes; a mapping another CPU still has when the page
 * under it is shared with a child or given back; notes and kills to one
 * that's running; many execs; heaps and files at the same moment. On one
 * CPU the same tests pass, and say less.
 */
enum {
	Nwork	= 4,		/* processes at once */
};

typedef struct Smp Smp;
struct Smp {
	Lock	l;
	volatile long n;
	long	sem[2*Nwork];
	volatile int stop;
	_Alignas(4096) volatile u64 page[512];
};
static Smp *sh;

/* f(i) in each of Nwork children at once: all of them well? */
static int
together(void (*f)(int))
{
	int pid[Nwork], ok;

	for(int i = 0; i < Nwork; i++){
		pid[i] = rfork(RFPROC|RFFDG);
		if(pid[i] == 0){
			f(i);
			exits(nil);
		}
	}
	ok = 1;
	for(int i = 0; i < Nwork; i++){
		Waitmsg *w;

		if((w = wait()) == nil)
			return 0;
		if(w->msg[0] != 0){
			print("smp: %s\n", w->msg);
			ok = 0;
		}
		free(w);
	}
	return ok;
}

static void
adder(int i)
{
	USED(i);
	for(int k = 0; k < 5000; k++){
		lock(&sh->l);
		sh->n++;
		unlock(&sh->l);
	}
}

/* two pairs hand a semaphore back and forth */
static void
pingpong(int i)
{
	long *s;

	s = &sh->sem[2*(i/2)];
	for(int k = 0; k < 1000; k++){
		while(semacquire(&s[i%2], 1) < 0)
			;
		sh->page[i]++;
		semrelease(&s[!(i%2)], 1);
	}
}

static void
meet(int i)
{
	uintptr v;

	for(uintptr k = 0; k < 1000; k++){
		v = (uintptr)rendezvous((void*)(uintptr)(0x1000 + i/2), (void*)(2*k + i%2));
		if(v != 2*k + !(i%2))
			exits("rendezvous: another's value");
	}
}

static int ring[Nwork+1][2];

/* a number goes round a ring of pipes, one more at each */
static void
passer(int i)
{
	long v;

	for(int k = 0; k < 500; k++){
		if(read(ring[i][1], &v, sizeof v) != sizeof v)
			exits("ring: a short read");
		if(v != k*Nwork + i)
			exits("ring: the wrong number");
		v++;
		if(write(ring[(i+1) % Nwork][0], &v, sizeof v) != sizeof v)
			exits("ring: a short write");
	}
}

/*
 * A page of the data segment is found in a buffer a page larger than it:
 * QBE aligns data to 64 bytes at most, so _Alignas(4096) is clang's only (D18).
 */
static void*
pagealign(char *buf)
{
	return (void*)(((uintptr)buf + 4095) & ~(uintptr)4095);
}

static char cowbuf[2*4096];
static volatile u64 *cowpage;
static volatile int cowstop;

static volatile int cowlost;

static void
cowwriter(int half)
{
	volatile u64 *p;

	p = cowpage + half*256;
	for(u64 k = 1; !cowstop; k++){
		for(int i = 0; i < 256; i++)
			p[i] = k;
		for(int i = 0; i < 256; i++)
			if(p[i] != k)
				cowlost++;
	}
	exits(nil);
}

/*
 * Two processes sharing our memory write a page, half each, all the time
 * while we make children, each of which gets that page copy-on-write: the
 * writers must lose their mappings, wherever they run, or a child sees its
 * page change, or what one writes goes to a copy the other no longer has.
 */
static void
cow(void)
{
	u64 was[8];
	int pid, bad1;

	cowpage = pagealign(cowbuf);
	cowstop = cowlost = 0;
	for(int half = 0; half < 2; half++)
		if(rfork(RFPROC|RFMEM|RFFDG) == 0)
			cowwriter(half);
	bad1 = 0;
	for(int n = 0; n < 100; n++){
		pid = rfork(RFPROC|RFFDG);
		if(pid == 0){
			for(int i = 0; i < 8; i++)
				was[i] = cowpage[i*60];
			for(int k = 0; k < 20000; k++)
				if(cowpage[k%8 * 60] != was[k%8])
					exits("changed");
			exits(nil);
		}
		if(pid < 0 || strcmp(waitfor(pid), "") != 0)
			bad1++;
	}
	cowstop = 1;
	waitall();
	expectn("a page written while children are made, seen to change by", bad1, 0);
	expectn("and of what its writers wrote, lost", cowlost, 0);
}

static char sharedbuf[2*8192 + 4096];

/*
 * Two processes sharing memory, each giving its part back and having a
 * call read into it or write from it: the fault that finds it again may
 * have to wait for the other's, in the middle of the call.
 */
static void
contender(int i)
{
	char name[16], want[16], *b;
	int fd;

	b = (char*)pagealign(sharedbuf) + i*8192;
	snprint(name, sizeof name, "/env/smp%d", i);
	for(int k = 0; k < 200; k++){
		snprint(want, sizeof want, "%d", i*1000 + k);
		segfree(b, 8192);
		strcpy(b + 4090, want);		/* across the edge of its pages */
		if((fd = create(name, OWRITE, 0664)) < 0 || write(fd, b + 4090, strlen(want)) != (long)strlen(want))
			exits("contended: a write failed");
		close(fd);
		segfree(b, 8192);
		if((fd = open(name, OREAD)) < 0 || read(fd, b + 4090, 16) != (long)strlen(want))
			exits("contended: a read failed");
		close(fd);
		if(strncmp(b + 4090, want, strlen(want)) != 0)
			exits("contended: another's value");
		segfree(b, 8192);
		if((fd = open("/proc", OREAD)) < 0 || read(fd, b + 100, 8000) <= 0)
			exits("contended: /proc failed");
		close(fd);
		segfree(b, 8192);
		if((fd = open("/proc/1/ctl", OREAD)) < 0 || read(fd, b + 4090, 512) <= 0 || strncmp(b + 4090, "pri ", 4) != 0)
			exits("contended: ctl failed");
		close(fd);
	}
	remove(name);
	exits(nil);
}

static void
contended(void)
{
	Waitmsg *w;
	int ok;

	for(int i = 0; i < 2; i++)
		if(rfork(RFPROC|RFMEM|RFFDG) == 0)
			contender(i);
	ok = 1;
	while((w = wait()) != nil){
		if(w->msg[0] != 0){
			print("smp: %s\n", w->msg);
			ok = 0;
		}
		free(w);
	}
	check("calls into memory another is giving back", ok);
}

/*
 * A child writes a shared page all the time while we give it back
 * (segfree) and at once take memory, which may be that frame: the child's
 * mapping must be gone by then, or what it writes turns up in ours.
 */
static void
freed(void)
{
	volatile u64 *p;
	char *top;
	int pid, bad1;

	sh->stop = 0;
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		while(!sh->stop)
			for(int i = 0; i < 512; i++)
				sh->page[i] = 0x5a5a5a5a5a5a5a5aULL;
		exits(nil);
	}
	bad1 = 0;
	for(int n = 0; n < 200; n++){
		while(sh->page[511] == 0 && n > 0)
			sleep(0);	/* until it's written there again */
		segfree((void*)sh->page, sizeof sh->page);
		top = sbrk(8*4096);
		if(top == (char*)-1){
			bad("sbrk", lasterr());
			break;
		}
		p = (u64*)top;
		for(int k = 0; k < 3; k++)
			for(int i = 0; i < 8*512; i += 7)
				if(p[i] != 0)
					bad1++;
		brk(top);
	}
	sh->stop = 1;
	waitfor(pid);
	expectn("a page given back while another writes it, found in new memory", bad1, 0);
}

/* what may be running on another CPU is killed, and noted, all the same */
static void
shot(void)
{
	int pid[Nwork], ok;

	ok = 1;
	for(int n = 0; n < 10; n++){
		for(int i = 0; i < Nwork; i++)
			if((pid[i] = rfork(RFPROC|RFFDG)) == 0)
				spin();
		sleep(n%3 * 10);
		for(int i = 0; i < Nwork; i++)
			postnote(PNPROC, pid[i], i%2 ? "kill" : "shot");
		for(int i = 0; i < Nwork; i++){
			Waitmsg *w;

			if((w = wait()) == nil){
				ok = 0;
				break;
			}
			if(strcmp(w->msg, "kill") != 0 && strcmp(w->msg, "shot") != 0)
				ok = 0;
			free(w);
		}
	}
	check("processes spinning on other CPUs, killed and noted", ok);
}

static void
execer(int i)
{
	char *args[] = {"hello", nil};
	int pid, fd;

	USED(i);
	for(int k = 0; k < 25; k++){
		pid = rfork(RFPROC|RFFDG);
		if(pid == 0){
			fd = open("/dev/null", OWRITE);
			dup(fd, 1);
			exec("/bin/hello", args);
			exits("exec failed");
		}
		if(pid < 0 || strcmp(waitfor(pid), "") != 0)
			exits("an exec failed");
	}
}

static void
heaper(int i)
{
	enum { N = 64 };
	u64 *p;
	int pid;

	for(int k = 0; k < 10; k++){
		p = (u64*)sbrk(N*4096);
		if(p == (u64*)-1)
			exits("sbrk failed");
		for(int j = 0; j < N*512; j += 64){
			if(p[j] != 0)
				exits("new memory isn't zero");
			p[j] = (u64)i << 32 | (u64)j;
		}
		pid = rfork(RFPROC|RFFDG);
		if(pid == 0){
			for(int j = 0; j < N*512; j += 64){
				if(p[j] != ((u64)i << 32 | (u64)j))
					exits("a child's memory isn't its parent's");
				p[j] = ~0ULL;
			}
			exits(nil);
		}
		for(int j = 0; j < N*512; j += 64)
			if(p[j] != ((u64)i << 32 | (u64)j))
				exits("memory changed");
		if(pid < 0 || strcmp(waitfor(pid), "") != 0)
			exits("a child's memory was wrong");
		brk(p);
	}
}

static void
filer(int i)
{
	char name[32];
	uchar b[512];
	int fd;

	snprint(name, sizeof name, "/tmp/smp.%d", i);
	for(int k = 0; k < 20; k++){
		if((fd = create(name, ORDWR, 0664)) < 0)
			exits("create failed");
		memset(b, i*32 + k, sizeof b);
		for(int j = 0; j < 8; j++)
			if(write(fd, b, sizeof b) != sizeof b)
				exits("a short write");
		for(int j = 0; j < 8; j++){
			memset(b, 0xff, sizeof b);
			if(pread(fd, b, sizeof b, j * sizeof b) != sizeof b || b[0] != i*32 + k || b[511] != i*32 + k)
				exits("another file's bytes");
		}
		close(fd);
		if(remove(name) < 0)
			exits("remove failed");
	}
}

static void
wirer(int i)
{
	char msg[16];

	for(int k = 0; k < 20; k++){
		snprint(msg, sizeof msg, "wired %d", (i + k) % Nwork);
		if(pctl(getpid(), msg) < 0)
			pctl(getpid(), "wired 0");	/* there are fewer */
		if(k%3 == 0)
			sleep(0);
		if(rfork(RFPROC|RFFDG) == 0)
			exits(nil);	/* wired as we are */
		waitall();
	}
	if(pctl(getpid(), "wired none") < 0)
		exits("wired none failed");
}

static void
ignore(void *u, char *n)
{
	USED(u);
	USED(n);
	noted(NCONT);
}

/*
 * Two pass a number back and forth through a pipe while the others note
 * them all the time: each read and write is cut short before it has moved
 * anything, or does it whole.
 */
static void
notedpair(int i)
{
	long v, want;
	int n;

	if(i >= 2){
		while(sh->sem[i - 2] == 0)
			sleep(0);
		for(int k = 0; !sh->stop; k++)
			postnote(PNPROC, sh->sem[k%2], "poke");
		return;
	}
	notify(ignore);
	sh->sem[i] = getpid();
	for(want = i; want < 1000; want += 2){
		while((n = read(ring[i][1], &v, sizeof v)) < 0)
			;
		if(n != sizeof v || v != want){
			sh->stop = 1;
			exits("notes: a number lost");
		}
		v++;
		while((n = write(ring[!i][0], &v, sizeof v)) < 0)
			;
		if(n != sizeof v){
			sh->stop = 1;
			exits("notes: a short write");
		}
	}
	sh->stop = 1;
}

/* names, in a namespace and an environment all four share, looked up and changed at once */
static void
namer(int i)
{
	char name[16], val[16], *s;
	Dir *d;
	int fd;

	snprint(name, sizeof name, "smp%d", i);
	for(int k = 0; k < 25; k++){
		snprint(val, sizeof val, "%d", i*1000 + k);
		if(putenv(name, val) < 0)
			exits("names: putenv failed");
		if(i%2)
			bind("/lib", "/n", MBEFORE);
		s = getenv(name);
		if(s == nil || strcmp(s, val) != 0)
			exits("names: another's value");
		free(s);
		if((fd = open("/proc", OREAD)) < 0)
			exits("names: no /proc");
		while(dirread(fd, &d) > 0)
			free(d);
		close(fd);
		if((fd = open("/lib/motd", OREAD)) < 0)
			exits("names: no /lib/motd");
		close(fd);
		if(i%2)
			unmount("/lib", "/n");
		else
			chdir(k%2 ? "/lib" : "/");
		snprint(val, sizeof val, "/env/smp%d", i);
		remove(val);
	}
}

/*
 * On one CPU, two processes that always wait before their turns are over,
 * and between them leave it no time, keep their priority; one that only
 * computes sinks below them. It must still be run.
 */
static void
starved(void)
{
	long n0, n1;
	int pid[3];
	char c;

	pctl(getpid(), "wired 0");
	sh->n = 0;
	sh->stop = 0;
	for(int i = 0; i < 2; i++)
		pipe(ring[i]);
	pid[2] = rfork(RFPROC|RFFDG);
	if(pid[2] == 0)
		for(;;)
			sh->n++;
	sleep(200);		/* it has sunk */
	for(int i = 0; i < 2; i++)
		if((pid[i] = rfork(RFPROC|RFFDG)) == 0){
			for(;;){
				read(ring[i][1], &c, 1);
				for(volatile int k = 0; k < 2000; k++)
					;
				write(ring[!i][0], &c, 1);
			}
		}
	for(int i = 0; i < 2; i++)
		write(ring[i][0], "x", 1);	/* two going round, so that one of the pair is always ready */
	sleep(500);
	n0 = sh->n;
	/*
	 * Aging counts ticks (a second ready, seen at the next whole second:
	 * up to two), and sleep counts time: a busy host delivers late ticks
	 * as one, so 2.5 s of time can hold less than two seconds of ticks.
	 * Starving is never running: wait up to ten seconds for it to.
	 */
	for(int t = 0; t < 100 && sh->n == n0; t++)
		sleep(100);
	n1 = sh->n;
	for(int i = 0; i < 3; i++)
		pctl(pid[i], "kill");
	waitall();
	for(int i = 0; i < 2; i++){
		close(ring[i][0]);
		close(ring[i][1]);
	}
	pctl(getpid(), "wired none");
	check("one that only computes is run among those that always wait", n1 > n0);
}

/* the calls a CPU has counted, or -1 if it isn't there */
static long
cpucalls(int cpu)
{
	char b[8192], key[16], *p;

	snprint(key, sizeof key, "cpu %d ", cpu);
	if(readfile("/dev/sysstat", b, sizeof b) < 0 || (p = strstr(b, key)) == nil || (p = strstr(p, "syscalls ")) == nil)
		return -1;
	return strtol(p + 9, nil, 10);
}

/* on each CPU there is, five thousand calls made wired to it are counted there */
static void
wiredto(void)
{
	char msg[16];
	long before;
	int ok;

	ok = 1;
	for(int i = 0; (before = cpucalls(i)) >= 0; i++){
		snprint(msg, sizeof msg, "wired %d", i);
		if(pctl(getpid(), msg) < 0)
			ok = 0;
		for(int k = 0; k < 5000; k++)
			seek(-1, 0, 0);
		if(cpucalls(i) - before < 5000)
			ok = 0;
	}
	pctl(getpid(), "wired none");
	check("calls made wired to each CPU are made there", ok);
}

static void
smpleak(void)
{
	together(execer);
	together(heaper);
}

static void
smp(void)
{
	long v;
	int ok;

	sect = "smp";
	if((sh = segattach(0, "shared", nil, sizeof *sh)) == nil){
		bad("segattach", lasterr());
		return;
	}
	ok = together(adder);
	check("a counter under a lock, four at once", ok && sh->n == Nwork*5000);
	sh->sem[0] = sh->sem[2] = 1;
	ok = together(pingpong);
	check("semaphores handed back and forth", ok && sh->page[0] == 1000 && sh->page[3] == 1000);
	check("rendezvous, a thousand each", together(meet));
	for(int i = 0; i < Nwork; i++)
		pipe(ring[i]);
	v = 0;
	write(ring[0][0], &v, sizeof v);
	check("a number round a ring of pipes", together(passer));
	check("and as far as it should", read(ring[0][1], &v, sizeof v) == sizeof v && v == 500*Nwork);
	for(int i = 0; i < Nwork; i++){
		close(ring[i][0]);
		close(ring[i][1]);
	}
	for(int i = 0; i < Nwork; i++)
		pipe(ring[i]);
	v = 0;
	write(ring[0][0], &v, sizeof v);
	sh->sem[0] = sh->sem[1] = 0;
	sh->stop = 0;
	check("a pipe's reader and writer noted all the while", together(notedpair));
	for(int i = 0; i < Nwork; i++){
		close(ring[i][0]);
		close(ring[i][1]);
	}
	check("names looked up, bound and changed by four", together(namer));
	cow();
	freed();
	contended();
	shot();
	check("a hundred execs, four at once", together(execer));
	check("heaps grown, forked, written and given back", together(heaper));
	check("files made, read and removed", together(filer));
	check("wired to one CPU after another", together(wirer));
	wiredto();
	starved();
	pctl(getpid(), "wired 64");
	expect("wired 64", lasterr(), "bad cpu: 64");
	pctl(getpid(), "wired no");
	expect("wired no", lasterr(), "bad cpu: no");
	segdetach(sh);
	alive();
	leak("execs and heaps", smpleak);
}

static void
usage(void)
{
	fprint(2, "usage: torture [all | procs | fds | pipes | notes | mem | smp | lines]...\n");
	exits("usage");
}

/* a second serial line, where there is one: its bytes and its terminal, and that a close is counted however it's opened */
static void
lines(void)
{
	static char *pair[2][2] = {{"#t/eia1", "#t/eia1cons"}, {"#t/eia1cons", "#t/eia1"}};
	int a, b;

	sect = "lines";
	if((a = open("#t/eia1ctl", OREAD)) < 0)
		return;
	close(a);
	for(int i = 0; i < 2; i++){
		a = open(pair[i][0], ORDWR|ORCLOSE);
		check("opened ORCLOSE", a >= 0);
		b = open(pair[i][1], ORDWR);
		expect("the other way meanwhile", b < 0 ? lasterr() : "", "file in use");
		close(a);
		b = open(pair[i][1], ORDWR);
		check("and after it's closed", b >= 0);
		close(b);
	}
}

void
main(int argc, char **argv)
{
	struct {
		char *name;
		void (*f)(void);
	} tab[] = {
		{"procs", procs},
		{"fds", fds},
		{"pipes", pipes},
		{"notes", notes},
		{"mem", mem},
		{"smp", smp},
		{"lines", lines},
	};
	int i, k;

	if(argc < 2)
		usage();
	for(i = 1; i < argc; i++){
		if(strcmp(argv[i], "all") == 0){
			for(k = 0; k < (int)nelem(tab); k++)
				tab[k].f();
			continue;
		}
		for(k = 0; k < (int)nelem(tab); k++)
			if(strcmp(argv[i], tab[k].name) == 0)
				break;
		if(k == (int)nelem(tab))
			usage();
		tab[k].f();
	}
	if(nbad > 0){
		snprint(buf, sizeof buf, "%d bad", nbad);
		exits(buf);
	}
	exits(nil);
}
