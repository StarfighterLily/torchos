#include <u.h>
#include <libc.h>
#include <flate.h>

/*
 * tcptest: TCP, as much of it as a program can see (docs/roadmap.md, N7).
 *
 *	tcptest [-v] [-n bytes] [-k] address	get and put that many, checked
 *	tcptest -g|-p ... address		only get, or only put
 *	tcptest -c conns ... address		so many connections at once
 *	tcptest -s address			answer them, in the background
 *
 * What's said is a line, "get N" or "put N", then N bytes and their CRC in
 * four, the high first; to a put the other end answers "ok" or "bad", a
 * line. tools/netpeer.py answers on the host as -s does here. -k keeps the
 * connection for the next (each has one of its own otherwise); -v says how
 * long each took.
 */

enum {
	Bufsize	= 32*1024,
};

static int verbose;
static vlong total = 1000000;
static uchar buf[Bufsize];

static void
usage(void)
{
	fprint(2, "usage: tcptest [-gkpv] [-n bytes] [-c conns] address\n\ttcptest -s address\n");
	exits("usage");
}

static u32 seed;

/* bytes nobody's likely to have sent by accident */
static void
fill(uchar *p, long n)
{
	long i;

	for(i = 0; i < n; i++){
		seed = seed*1103515245 + 12345;
		p[i] = seed >> 16;
	}
}

static vlong
number(char *s)
{
	vlong v;

	v = 0;
	for(; *s >= '0' && *s <= '9'; s++)
		v = v*10 + (*s - '0');
	if(*s == 'k' || *s == 'K')
		v *= 1024;
	else if(*s == 'm' || *s == 'M')
		v *= 1024*1024;
	return v;
}

/* a line, without its newline: -1 at the end */
static int
readline(int fd, char *s, int n)
{
	int i;

	for(i = 0; i < n-1; i++){
		if(read(fd, s+i, 1) != 1)
			return -1;
		if(s[i] == '\n')
			break;
	}
	s[i] = 0;
	return i;
}

static int
readn(int fd, uchar *p, long n)
{
	long k, done;

	for(done = 0; done < n; done += k)
		if((k = read(fd, p+done, n-done)) <= 0)
			return -1;
	return 0;
}

/* n bytes and their CRC from fd: 0 if they agree, 1 if they don't, -1 if they don't come */
static int
take(int fd, vlong n)
{
	uchar c[4];
	u32 crc;
	long k;

	crc = 0;
	for(; n > 0; n -= k){
		k = read(fd, buf, n < Bufsize ? n : Bufsize);
		if(k <= 0)
			return -1;
		crc = crc32(crc, buf, k);
	}
	if(readn(fd, c, 4) < 0)
		return -1;
	return crc == ((u32)c[0]<<24 | c[1]<<16 | c[2]<<8 | c[3]) ? 0 : 1;
}

static int
give(int fd, vlong n)
{
	uchar c[4];
	u32 crc;
	long k;

	crc = 0;
	for(; n > 0; n -= k){
		k = n < Bufsize ? n : Bufsize;
		fill(buf, k);
		crc = crc32(crc, buf, k);
		if(write(fd, buf, k) != k)
			return -1;
	}
	c[0] = crc>>24;
	c[1] = crc>>16;
	c[2] = crc>>8;
	c[3] = crc;
	return write(fd, c, 4) == 4 ? 0 : -1;
}

static void
took(char *what, vlong ns)
{
	if(verbose)
		print("%s: %lld ms, %lld KB/s\n", what, ns/1000000, total*1000000 / (ns/1000 + 1) / 1024);
}

static char*
get(int fd)
{
	vlong t;
	int r;

	t = nsec();
	if(fprint(fd, "get %lld\n", total) < 0)
		return "get: can't ask";
	r = take(fd, total);
	if(r < 0)
		return "get: it ended early";
	if(r > 0)
		return "get: not what was sent";
	took("get", nsec() - t);
	return nil;
}

static char*
put(int fd)
{
	char line[16];
	vlong t;

	t = nsec();
	if(fprint(fd, "put %lld\n", total) < 0 || give(fd, total) < 0)
		return "put: can't send";
	if(readline(fd, line, sizeof line) < 0)
		return "put: no answer";
	if(strcmp(line, "ok") != 0)
		return "put: not what was sent";
	took("put", nsec() - t);
	return nil;
}

/* gets and puts over the connection fd, which are asked for by whoever's at its other end */
static void
serve(int fd)
{
	char line[64];
	vlong n;

	seed = nsec();
	while(readline(fd, line, sizeof line) > 0){
		n = number(line + 4);
		if(strncmp(line, "get ", 4) == 0){
			if(give(fd, n) < 0)
				return;
		}else if(strncmp(line, "put ", 4) == 0){
			switch(take(fd, n)){
			case -1:
				return;
			case 0:
				fprint(fd, "ok\n");
				break;
			default:
				fprint(fd, "bad\n");
			}
		}else
			return;
	}
}

static void
server(char *addr)
{
	char dir[Netdirlen], ndir[Netdirlen];
	int afd, cfd, fd;

	if((afd = announce(netmkaddr(addr, "tcp", nil), dir)) < 0)
		sysfatal("announce %s: %r", addr);
	switch(rfork(RFPROC|RFFDG|RFNOTEG|RFNOWAIT)){
	case -1:
		sysfatal("rfork: %r");
	case 0:
		break;
	default:
		exits(nil);
	}
	for(;;){
		if((cfd = listen(dir, ndir)) < 0)
			sysfatal("listen: %r");
		switch(rfork(RFPROC|RFFDG|RFNOWAIT)){
		case -1:
			fprint(2, "tcptest: rfork: %r\n");
			break;
		case 0:
			close(afd);
			fd = accept(cfd, ndir);
			close(cfd);
			if(fd >= 0)
				serve(fd);
			exits(nil);
		}
		close(cfd);
	}
}

static char*
run(char *addr, int gets, int puts, int keep)
{
	char *e;
	int fd;

	fd = -1;
	if(gets){
		if((fd = dial(netmkaddr(addr, "tcp", nil), nil, nil, nil)) < 0)
			sysfatal("%s: %r", addr);
		if((e = get(fd)) != nil)
			return e;
		if(!keep){
			close(fd);
			fd = -1;
		}
	}
	if(puts){
		if(fd < 0 && (fd = dial(netmkaddr(addr, "tcp", nil), nil, nil, nil)) < 0)
			sysfatal("%s: %r", addr);
		if((e = put(fd)) != nil)
			return e;
	}
	if(fd >= 0)
		close(fd);
	return nil;
}

void
main(int argc, char **argv)
{
	int gets, puts, conns, keep, srv, i, bad;
	Waitmsg *w;
	char *e;

	argv0 = "tcptest";
	gets = puts = 1;
	conns = 1;
	keep = srv = 0;
	ARGBEGIN{
	case 'g':
		puts = 0;
		break;
	case 'p':
		gets = 0;
		break;
	case 'k':
		keep = 1;
		break;
	case 'v':
		verbose = 1;
		break;
	case 's':
		srv = 1;
		break;
	case 'n':
		total = number(EARGF(usage()));
		break;
	case 'c':
		conns = atoi(EARGF(usage()));
		break;
	default:
		usage();
	}ARGEND
	if(argc != 1 || conns < 1 || !(gets || puts))
		usage();
	if(srv)
		server(argv[0]);
	seed = nsec();
	if(conns == 1){
		if((e = run(argv[0], gets, puts, keep)) != nil){
			print("%s: %r\n", e);
			exits(e);
		}
	}else{
		bad = 0;
		for(i = 0; i < conns; i++)
			switch(fork()){
			case -1:
				sysfatal("fork: %r");
			case 0:
				seed += i;
				if((e = run(argv[0], gets, puts, keep)) != nil)
					print("%s: %r\n", e);
				exits(e);
			}
		while((w = wait()) != nil){
			if(w->msg[0] != 0)
				bad++;
			free(w);
		}
		if(bad){
			print("%d of %d failed\n", bad, conns);
			exits("failed");
		}
	}
	print("ok\n");
	exits(nil);
}
