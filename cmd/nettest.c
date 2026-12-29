#include <u.h>
#include <libc.h>
#include <ip.h>

/*
 * nettest: #I's files, through the loopback (docs/roadmap.md, N7): what
 * each does, what it refuses, and the error it refuses it with. Each group
 * of checks prints its name and ok; one that fails, a line that says BAD.
 *
 *	nettest [group ...]
 */

typedef struct Group Group;
struct Group {
	char	*name;
	void	(*f)(void);
};

static char *group;
static int nbad;
static uchar big[70000], got[70000];

static void
bad(char *what)
{
	char e[ERRMAX];

	snprint(e, sizeof e, "%r");
	print("BAD %s: %s: %s\n", group, what, e);
	nbad++;
}

static void
check(int ok, char *what)
{
	if(!ok)
		bad(what);
}

/* the last call failed, with this error */
static void
failed(int failed, char *err, char *what)
{
	char e[ERRMAX];

	snprint(e, sizeof e, "%r");
	if(!failed)
		print("BAD %s: %s: it worked\n", group, what);
	else if(strcmp(e, err) != 0)
		print("BAD %s: %s: \"%s\", not \"%s\"\n", group, what, e, err);
	else
		return;
	nbad++;
}

static void
onnote(void *u, char *note)
{
	USED(u);
	noted(strcmp(note, "alarm") == 0 ? NCONT : NDFLT);
}

/* the file's text, in a static buffer */
static char*
text(char *name)
{
	static char buf[4096];
	int fd, n;

	buf[0] = 0;
	if((fd = open(name, OREAD)) < 0)
		return buf;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	return buf;
}

static int
put(char *name, char *s)
{
	int fd, r;

	if((fd = open(name, OWRITE)) < 0)
		return -1;
	r = write(fd, s, strlen(s)) == (long)strlen(s) ? 0 : -1;
	close(fd);
	return r;
}

/* a new conversation of proto: its ctl, and its directory in dir */
static int
clone(char *proto, char *dir)
{
	char name[64], num[16];
	int fd, n;

	snprint(name, sizeof name, "/net/%s/clone", proto);
	if((fd = open(name, ORDWR)) < 0)
		return -1;
	n = read(fd, num, sizeof num - 1);
	if(n <= 0){
		close(fd);
		return -1;
	}
	num[n] = 0;
	snprint(dir, 64, "/net/%s/%s", proto, num);
	return fd;
}

static int
ctl(int fd, char *s)
{
	return write(fd, s, strlen(s)) == (long)strlen(s) ? 0 : -1;
}

static int
opend(char *dir, char *file)
{
	char name[96];

	snprint(name, sizeof name, "%s/%s", dir, file);
	return open(name, ORDWR);
}

/* the port in a conversation's local file */
static int
lport(char *dir)
{
	char name[96], *p;

	snprint(name, sizeof name, "%s/local", dir);
	p = strchr(text(name), '!');
	return p != nil ? atoi(p+1) : 0;
}

static char*
state(char *dir)
{
	static char buf[64];
	char name[96], *t;
	int i;

	snprint(name, sizeof name, "%s/status", dir);
	t = text(name);
	for(i = 0; t[i] != 0 && t[i] != ' ' && t[i] != '\n' && i < (int)sizeof buf - 1; i++)
		buf[i] = t[i];
	buf[i] = 0;
	return buf;
}

static void
tfiles(void)
{
	char dir[64], name[96];
	int c, d;
	Dir st;

	check((c = clone("tcp", dir)) >= 0, "clone");
	check(dirstat(dir, &st) == 0 && (st.mode & DMDIR), "its directory");
	check(strcmp(state(dir), "Closed") == 0, "Closed");
	d = opend(dir, "data");
	check(d >= 0, "open data");
	failed(read(d, got, 10) < 0, "not connected", "read of one that isn't");
	failed(write(d, got, 10) < 0, "not connected", "write of one that isn't");
	close(d);
	snprint(name, sizeof name, "%s/ctl", dir);
	check(strcmp(text(name), "ttl 64\nnagle on\nkeepalive off\n") == 0, "ctl by name");
	check(put(name, text(name)) == 0, "written back");
	failed(ctl(c, "frob") < 0, "unknown control message: frob", "frob");
	failed(ctl(c, "ttl 0") < 0, "out of range: 0", "ttl 0");
	failed(ctl(c, "ttl x") < 0, "bad number: x", "ttl x");
	failed(ctl(c, "connect") < 0, "unknown control message: connect", "connect nowhere");
	failed(ctl(c, "connect 127.0.0.1!0") < 0, "no port", "connect to port 0");
	failed(ctl(c, "connect 0.0.0.0!1") < 0, "no machine has that address: 0.0.0.0!1", "connect to nobody");
	failed(ctl(c, "connect 127.0.0.1!70000") < 0, "out of range: 70000", "connect to a port there isn't");
	failed(ctl(c, "connect 192.0.2.1!1") < 0, "no route", "connect with no way there");
	failed(ctl(c, "announce 192.0.2.1!1") < 0, "not an address of this machine: 192.0.2.1!1", "announce another's");
	failed(opend(dir, "listen") < 0, "not announced", "listen to one that isn't");
	failed(opend(dir, "local") < 0, "permission denied", "open local to write");
	failed(opend(dir, "nonesuch") < 0, "file does not exist", "nonesuch");
	check(ctl(c, "keepalive 5000\nnagle off\nttl 3") == 0, "several at once");
	check(strcmp(text(name), "ttl 3\nnagle off\nkeepalive 5000\n") == 0, "and read back");
	close(c);
	failed(dirstat(dir, &st) < 0, "file does not exist", "gone once it's closed");
	failed(open("/net/udp/0/listen", ORDWR) < 0, "file does not exist", "udp hasn't listen");
	failed(create("/net/x", OWRITE, 0666) < 0, "mounted directory forbids creation", "create");
	failed(remove("/net/arp") < 0, "permission denied", "remove");
}

static void
tudp(void)
{
	char sdir[64], cdir[64], s[64], from[Udpheaders+64];
	int sc, sd, cc, cd, i, n, port;

	sc = clone("udp", sdir);
	check(ctl(sc, "announce 0") == 0, "announce any port");
	port = lport(sdir);
	check(port >= 49152, "a port of the kernel's choosing");
	sd = opend(sdir, "data");
	cc = clone("udp", cdir);
	snprint(s, sizeof s, "connect 127.0.0.1!%d", port);
	check(ctl(cc, s) == 0, "connect");
	check(ctl(cc, s) == 0, "connect again, the same");
	failed(ctl(cc, "connect 127.0.0.1!1") < 0, "connected or announced already", "connect elsewhere");
	cd = opend(cdir, "data");
	snprint(s, sizeof s, "announce %d", port);
	i = clone("udp", from);
	failed(ctl(i, s) < 0, "the port is in use", "announce what's announced");
	snprint(s, sizeof s, "announce 127.0.0.1!%d", port);
	failed(ctl(i, s) < 0, "the port is in use", "and on one address");
	close(i);

	failed(write(sd, "x", 1) < 0, "not connected", "write of one that's announced");
	for(i = 0; i < (int)sizeof big; i++)
		big[i] = i*7 + (i>>8);
	check(write(cd, "one", 3) == 3 && write(cd, "two", 3) == 3 && write(cd, "", 0) == 0, "write");
	check(read(sd, got, 100) == 3 && memcmp(got, "one", 3) == 0, "a datagram a read");
	check(read(sd, got, 2) == 2 && memcmp(got, "tw", 2) == 0, "as much as fits");
	check(read(sd, got, 100) == 0, "an empty one");
	check(write(cd, big, 60000) == 60000, "a long one");
	n = read(sd, got, sizeof got);
	check(n == 60000 && memcmp(got, big, 60000) == 0, "read whole");
	check(write(cd, big, 65507) == 65507 && read(sd, got, sizeof got) == 65507, "the longest there is");
	failed(write(cd, big, 65508) < 0, "too long for a datagram", "one longer");

	/* who sent it, and an answer */
	check(ctl(sc, "headers") == 0, "headers");
	write(cd, "who", 3);
	n = read(sd, from, sizeof from);
	check(n == Udpheaders + 3 && memcmp(from + Udpheaders, "who", 3) == 0, "with headers");
	check(udpgetip((uchar*)from) == 0x7f000001 && udpgetip((uchar*)from + 16) == 0x7f000001, "from whom");
	check(nhgets((uchar*)from + 48) == lport(cdir) && nhgets((uchar*)from + 50) == port, "and the ports");
	memmove(from + Udpheaders, "you", 3);
	check(write(sd, from, Udpheaders + 3) == Udpheaders + 3, "answered");
	check(read(cd, got, 100) == 3 && memcmp(got, "you", 3) == 0, "and the answer");
	failed(write(sd, from, 10) < 0, "too long for a datagram", "less than headers");

	/* more than it'll keep */
	for(i = 0; i < 300; i++)
		write(cd, big, 10);
	for(n = 0; n < 300; n++){
		alarm(300);
		if(read(sd, from, sizeof from) < 0)
			break;
	}
	alarm(0);
	check(n > 50 && n < 300, "some of 300 unread");
	alarm(100);
	failed(read(sd, got, 100) < 0, "interrupted", "nothing to read");
	alarm(0);
	close(sd);
	close(sc);

	/* nobody there now */
	check(write(cd, "anyone", 6) == 6, "write to nobody");
	alarm(2000);
	failed(read(cd, got, 100) < 0, "connection refused", "read of what nobody answers");
	alarm(0);
	close(cd);
	close(cc);
}

/* a pair of connected ends: 0, or -1; the listener is left in *l if it's wanted */
static int
pair(int *a, int *b, int *l)
{
	char dir[Netdirlen], ndir[Netdirlen], addr[64];
	int afd, cfd, pid;

	if((afd = announce("tcp!127.0.0.1!0", dir)) < 0)
		return -1;
	snprint(addr, sizeof addr, "tcp!127.0.0.1!%d", lport(dir));
	pid = -1;
	/* connect returns once the other end has answered, listened to or not */
	if((*a = dial(addr, nil, nil, nil)) < 0 || (cfd = listen(dir, ndir)) < 0){
		close(afd);
		return -1;
	}
	USED(pid);
	*b = accept(cfd, ndir);
	close(cfd);
	if(l != nil)
		*l = afd;
	else
		close(afd);
	return *b >= 0 ? 0 : -1;
}

static void
ttcp(void)
{
	char dir[64], s[64], ndir[64];
	int a, b, c, i, n, pid, afd, port;
	long done;
	char *e;

	/* nobody */
	c = clone("tcp", dir);
	failed(ctl(c, "connect 127.0.0.1!1") < 0, "connection refused", "connect to nobody");
	check(strcmp(state(dir), "Closed") == 0, "Closed after that");
	close(c);

	check(pair(&a, &b, nil) == 0, "a connection");
	check(write(a, "hello", 5) == 5 && read(b, got, 100) == 5 && memcmp(got, "hello", 5) == 0, "there");
	check(write(b, "goodbye", 7) == 7 && read(a, got, 100) == 7 && memcmp(got, "goodbye", 7) == 0, "and back");
	check(write(a, "", 0) == 0 && write(a, "x", 1) == 1 && read(b, got, 100) == 1, "an empty write is nothing");
	alarm(100);
	failed(read(a, got, 100) < 0, "interrupted", "nothing to read");
	alarm(0);
	close(b);
	check(read(a, got, 100) == 0, "the end");
	check(read(a, got, 100) == 0, "and again");
	close(a);

	/* both ways at once, more than the buffers hold */
	check(pair(&a, &b, nil) == 0, "another");
	pid = fork();
	if(pid == 0){
		close(a);
		if(fork() == 0){
			for(i = 0; i < 40; i++)
				if(write(b, big, sizeof big) != sizeof big)
					exits("write");
			exits(nil);
		}
		for(done = 0; done < 40L*(long)sizeof big; done += n)
			if((n = read(b, got, sizeof got)) <= 0)
				exits("read");
		n = waitpid();
		exits(nil);
	}
	close(b);
	if(fork() == 0){
		for(i = 0; i < 40; i++)
			if(write(a, big, sizeof big) != sizeof big)
				exits("write");
		exits(nil);
	}
	i = 0;
	for(done = 0; done < 40L*(long)sizeof big; done += n){
		if((n = read(a, got, sizeof got)) <= 0)
			break;
		for(c = 0; c < n; c++)
			if(got[c] != big[(done + c) % sizeof big])
				i = 1;
	}
	check(done == 40L*(long)sizeof big, "all of it");
	check(i == 0, "and what was sent");
	close(a);
	for(i = 0; i < 2; i++)
		check(waitpid() > 0, "the ends of those");

	/* a writer with nobody reading, interrupted; then the other end goes */
	check(pair(&a, &b, nil) == 0, "a third");
	alarm(300);
	for(n = 0; write(a, big, sizeof big) > 0; n++)
		;
	failed(1, "interrupted", "a write that can't go on");
	alarm(0);
	check(n < 100, "it isn't all kept");
	close(b);		/* with it unread: a reset */
	sleep(50);
	failed(read(a, got, 100) < 0, "connection reset", "read after that");
	failed(write(a, "x", 1) < 0, "connection reset", "write after that");
	close(a);

	/* hangup */
	check(pair(&a, &b, nil) == 0, "a fourth");
	fd2path(a, s, sizeof s);
	if((e = strrchr(s, '/')) != nil)
		strcpy(e, "/ctl");
	check(put(s, "hangup") == 0, "hangup");
	failed(read(b, got, 10) < 0, "connection reset", "the other end's");
	failed(read(a, got, 10) < 0, "hangup", "this end's");
	close(a);
	close(b);

	/* calls wait to be taken, in order */
	afd = announce("tcp!*!0", dir);
	port = lport(dir);
	snprint(s, sizeof s, "tcp!127.0.0.1!%d", port);
	a = dial(s, nil, nil, nil);
	b = dial(s, nil, nil, nil);
	check(a >= 0 && b >= 0, "two calls");
	check(write(a, "first", 5) == 5 && write(b, "second", 6) == 6, "something said");
	/* looked at, as netstat does, they're still calls; and one that's open meanwhile stays so when it's closed */
	i = -1;
	for(n = 0; n < 30; n++){
		snprint(ndir, sizeof ndir, "/net/tcp/%d/status", n);
		if(strncmp(text(ndir), "Established", 11) == 0){
			snprint(ndir, sizeof ndir, "/net/tcp/%d/local", n);
			if(atoi(strchr(text(ndir), '!') != nil ? strchr(text(ndir), '!') + 1 : "0") == port && i < 0)
				i = open(ndir, OREAD);
		}
	}
	check(i >= 0, "a call nobody's taken, by its name");
	c = listen(dir, ndir);
	close(i);
	i = accept(c, ndir);
	n = read(i, got, 100);
	check(n == 5 && memcmp(got, "first", 5) == 0, "the first first");
	check(strncmp(state(ndir), "Established", 11) == 0, "Established");
	close(i);
	close(c);
	/* and one that nobody's taken when its listener goes is reset */
	close(afd);
	sleep(50);
	failed(read(b, got, 10) < 0, "connection reset", "one never taken");
	close(a);
	close(b);
	alarm(100);
	failed(dial(s, nil, nil, nil) < 0, "connection refused", "nobody listens any more");
	alarm(0);

	/* no more than a listener's backlog wait */
	afd = announce("tcp!*!0", dir);
	snprint(s, sizeof s, "tcp!127.0.0.1!%d", lport(dir));
	for(n = 0; n < 100; n++){
		alarm(300);
		if(dial(s, nil, nil, nil) < 0)
			break;
	}
	alarm(0);
	check(n == 64, "64 calls wait");
	/* and one that can't be made can be hung up */
	c = clone("tcp", ndir);
	if(fork() == 0){
		snprint(s, sizeof s, "connect 127.0.0.1!%d", lport(dir));
		failed(ctl(c, s) < 0, "hangup", "a call that's hung up");
		exits(nil);
	}
	sleep(200);
	check(ctl(c, "hangup") == 0, "hung up");
	check(waitpid() > 0, "its caller");
	close(c);
	close(afd);
	for(i = 3; i < 200; i++)
		close(i);
}

/* many at once, each through a process of its own */
static void
tmany(void)
{
	char dir[Netdirlen], ndir[Netdirlen], s[64];
	int afd, i, j, fd, cfd, n, failed;
	Waitmsg *w;

	afd = announce("tcp!*!0", dir);
	snprint(s, sizeof s, "tcp!127.0.0.1!%d", lport(dir));
	for(i = 0; i < 4; i++)
		if(fork() == 0){
			close(afd);
			for(j = 0; j < 25; j++){
				if((fd = dial(s, nil, nil, nil)) < 0)
					exits("dial");
				memset(got, i*25 + j, 5000);
				if(write(fd, got, 5000) != 5000)
					exits("write");
				for(n = 0; n < 5000; n += cfd)
					if((cfd = read(fd, got+n, 5000-n)) <= 0)
						exits("read");
				for(n = 0; n < 5000; n++)
					if(got[n] != (uchar)(i*25 + j))
						exits("not what was sent");
				close(fd);
			}
			exits(nil);
		}
	if(fork() == 0){
		for(i = 0; i < 100; i++){
			if((cfd = listen(dir, ndir)) < 0)
				exits("listen");
			if(fork() == 0){
				fd = accept(cfd, ndir);
				while((n = read(fd, got, sizeof got)) > 0)
					if(write(fd, got, n) != n)
						break;
				exits(nil);
			}
			close(cfd);
			while(i % 8 == 7 && waitpid() > 0)
				;
		}
		while(waitpid() > 0)
			;
		exits(nil);
	}
	failed = 0;
	while((w = wait()) != nil){
		if(w->msg[0] != 0){
			print("BAD many: %s\n", w->msg);
			failed = 1;
		}
		free(w);
	}
	nbad += failed;
	close(afd);
}

static void
tifc(void)
{
	char dir[64], name[96];
	int c;

	check(strcmp(text("/net/ipifc/0/ctl"), "bind loopback\nadd 127.0.0.1 255.0.0.0\nmtu 16384\n") == 0, "the loopback");
	check(put("/net/ipifc/0/ctl", text("/net/ipifc/0/ctl")) == 0, "written back");
	failed(put("/net/ipifc/0/ctl", "unbind") < 0, "the loopback stays", "unbind it");
	failed(put("/net/ipifc/0/ctl", "add 10.0.0.1 255.0.0.0") < 0, "the loopback's addresses are 127's", "give it another");
	failed(put("/net/ipifc/0/ctl", "add 127.0.0.1 255.255.0.0") < 0, "that address is there with another mask", "another mask");
	failed(put("/net/ipifc/0/ctl", "add 127.0.0.2 255.0.255.0") < 0, "bad mask: 255.0.255.0", "a mask that isn't one");
	failed(put("/net/ipifc/0/ctl", "add 127.0.0.256 255.0.0.0") < 0, "bad address: 127.0.0.256", "an address that isn't");
	failed(put("/net/ipifc/0/ctl", "remove 127.0.0.9") < 0, "the interface hasn't that address", "remove what isn't there");
	failed(put("/net/ipifc/0/ctl", "mtu 100") < 0, "out of range: 100", "mtu 100");
	check(put("/net/ipifc/0/ctl", "add 127.9.0.1 /16") == 0, "another of 127's");
	check(strstr(text("/net/iproute"), "add 127.9.0.0 255.255.0.0 127.9.0.1\n") != nil, "and its route");
	check(strstr(text("/net/ipselftab"), "127.9.0.1 0\n") != nil, "and in ipselftab");
	check(put("/net/ipifc/0/ctl", "remove 127.9.0.1") == 0, "gone again");
	check(strstr(text("/net/iproute"), "127.9.0.0") == nil, "and its route");

	check((c = clone("ipifc", dir)) >= 0, "clone");
	snprint(name, sizeof name, "%s/ctl", dir);
	failed(ctl(c, "add 10.0.0.1 255.0.0.0") < 0, "the interface isn't bound", "add to one that isn't bound");
	failed(ctl(c, "bind ether /net/tcp") < 0, "not an Ethernet: /net/tcp", "bind what isn't one");
	failed(ctl(c, "bind ether /net/nonesuch") < 0, "file does not exist", "bind what isn't there");
	failed(ctl(c, "bind frob /net/x") < 0, "unknown control message: bind frob /net/x", "bind frob");
	check(strcmp(text(name), "") == 0, "nothing in it");
	close(c);

	failed(put("/net/iproute", "add 10.0.0.1 255.0.0.0 127.0.0.1") < 0, "10.0.0.1 isn't a network of mask 255.0.0.0", "a route to what isn't a network");
	failed(put("/net/iproute", "add 10.0.0.0 255.0.0.0 192.0.2.1") < 0, "no way to the gateway 192.0.2.1", "by a gateway that isn't there");
	failed(put("/net/iproute", "add 10.0.0.0 255.0.0.0 127.0.0.1") < 0, "127.0.0.1 is this machine", "by this machine");
	failed(put("/net/iproute", "remove 10.0.0.0 255.0.0.0") < 0, "no such route", "remove what isn't there");
	failed(put("/net/iproute", "remove 127.0.0.0 255.0.0.0") < 0, "that network's route goes with its interface's address", "remove the loopback's");
	failed(put("/net/iproute", "frob") < 0, "unknown control message: frob", "iproute frob");
	failed(put("/net/arp", "add 10.0.0.1 525400000001") < 0, "10.0.0.1 isn't on an Ethernet of ours", "arp for nowhere");
	failed(put("/net/arp", "frob") < 0, "unknown control message: frob", "arp frob");
	check(put("/net/arp", "flush") == 0, "arp flush");
	put("/net/iproute", "help");
	check(strncmp(text("/net/iproute"), "add network mask gateway\n", 25) == 0, "iproute's help");
	put("/net/arp", "help");
	check(strncmp(text("/net/arp"), "add address ether\n", 18) == 0, "arp's help");
	check(put("/net/ndb", "sys=x ip=10.0.0.1\n") == 0 && strstr(text("/net/ndb"), "sys=x") != nil, "ndb");
	c = open("/net/ndb", OWRITE|OTRUNC);
	close(c);
	check(strcmp(text("/net/ndb"), "") == 0, "ndb emptied");
	c = open("/net/ndb", OWRITE);
	failed(pwrite(c, big, 5000, 0) < 0, "file too big", "more than ndb holds");
	close(c);
}

static void
ticmp(void)
{
	char dir[64];
	uchar m[64];
	int c, d, n;

	c = clone("icmp", dir);
	check(ctl(c, "connect 127.0.0.1!1") == 0, "connect");
	d = opend(dir, "data");
	memset(m, 0, sizeof m);
	m[0] = 8;
	hnputs(m+6, 7);
	memmove(m+8, "some data", 9);
	check(write(d, m, 17) == 17, "an echo");
	alarm(1000);
	n = read(d, got, sizeof got);
	alarm(0);
	check(n == 17 && got[0] == 0 && nhgets(got+6) == 7 && memcmp(got+8, "some data", 9) == 0, "and its answer");
	check(n == 17 && ipcksum(got, n, 0) == 0, "with a checksum");
	m[0] = 5;
	failed(write(d, m, 17) < 0, "only echo requests may be sent", "a redirect");
	failed(write(d, m, 4) < 0, "an ICMP message is 8 bytes or more", "a short one");
	failed(ctl(c, "announce 5") < 0, "it can't be announced", "announce");
	close(d);
	close(c);
}

/* as many conversations as there may be, and one more */
static void
tlimit(void)
{
	int fds[2], i, n, total;
	char c;

	total = 0;
	if(pipe(fds) < 0){
		bad("pipe");
		return;
	}
	for(i = 0; i < 3; i++)
		if(fork() == 0){
			for(n = 0; n < 400; n++)
				if(open("/net/tcp/clone", ORDWR) < 0)
					break;
			if(n < 400)
				failed(1, "tcp: 1024 conversations already", "one too many");
			c = n/4;
			write(fds[1], &c, 1);
			sleep(400);
			exits(nil);
		}
	for(i = 0; i < 3; i++)
		if(read(fds[0], &c, 1) == 1)
			total += (uchar)c*4;
	check(total >= 1000 && total <= 1024, "a thousand or so (those in Time_wait give way)");
	for(i = 0; i < 3; i++)
		waitpid();
	close(fds[0]);
	close(fds[1]);
}

/* a port the kernel chose isn't chosen again soon: who had it last may still be remembered at the other end */
static void
tports(void)
{
	static uchar seen[65536/8];
	char dir[64];
	int c, i, port, again;

	again = 0;
	for(i = 0; i < 500; i++){
		c = clone("udp", dir);
		check(ctl(c, "connect 127.0.0.1!9") == 0, "connect");
		port = lport(dir);
		check(port >= 49152, "a port of the kernel's choosing");
		if(seen[port/8] & 1<<port%8)
			again++;
		seen[port/8] |= 1<<port%8;
		close(c);
	}
	check(again == 0, "500 in a row, none twice");
}

static Group groups[] = {
	{"files",	tfiles},
	{"ifc",		tifc},
	{"icmp",	ticmp},
	{"udp",		tudp},
	{"tcp",		ttcp},
	{"ports",	tports},
	{"many",	tmany},
	{"limit",	tlimit},
};

void
main(int argc, char **argv)
{
	int i, j, was;

	notify(onnote);
	for(i = 0; i < (int)nelem(groups); i++){
		for(j = 1; j < argc && strcmp(argv[j], groups[i].name) != 0; j++)
			;
		if(argc > 1 && j == argc)
			continue;
		group = groups[i].name;
		was = nbad;
		groups[i].f();
		print("%s: %s\n", group, nbad == was ? "ok" : "bad");
	}
	exits(nbad ? "bad" : nil);
}
