#include <u.h>
#include <libc.h>
#include <fcall.h>

/*
 * mcalls: the mount driver (#M, N4) against a 9P server of its own,
 * Flare's mcalls for the native kernel. The server is a child speaking
 * 9P2000 over a pipe, written here with fcall.h alone so it can also
 * misbehave on purpose: a read it never answers until it's flushed, one
 * it answers just before the flush, a malformed reply, a bad stat
 * record, a bad version, an attach refused, a server that dies.
 *
 * The client mounts it and tries each call: reads in pieces, seeks,
 * creates and writes, wstat, a process interrupted mid-request and one
 * killed, many requests outstanding at once, unmount (the server sees
 * the end and exits), a union. The server keeps count of what it saw,
 * which the client reads from its file log; everything printed is the
 * same on every run.
 */

enum {
	Msize	= 8192 + IOHDRSZ,
	Nfid	= 64,
	Npend	= 8,
	Datamax	= 32*1024,

	/* the server's files: a node per file, its qid path */
	Nroot = 0, Nhello, Nbig, Nslow, Nlate, Nerr, Nbad, Nbadstat, Nlog, Nw, Nsub, Nsubx, Nmade, Nnode,

	/* how the server is to behave */
	Sgood = 0, Sbadversion, Sclose,
};

typedef struct Node Node;
struct Node {
	char	*name;
	int	parent;
	int	dir;
	int	exists;
};

static Node node[Nnode] = {
	[Nroot] = {"/", Nroot, 1, 1},
	[Nhello] = {"hello", Nroot, 0, 1},
	[Nbig] = {"big", Nroot, 0, 1},
	[Nslow] = {"slow", Nroot, 0, 1},
	[Nlate] = {"late", Nroot, 0, 1},
	[Nerr] = {"err", Nroot, 0, 1},
	[Nbad] = {"bad", Nroot, 0, 1},
	[Nbadstat] = {"badstat", Nroot, 0, 1},
	[Nlog] = {"log", Nroot, 0, 1},
	[Nw] = {"w", Nroot, 0, 1},
	[Nsub] = {"sub", Nroot, 1, 1},
	[Nsubx] = {"x", Nsub, 0, 1},
	[Nmade] = {nil, Nroot, 0, 0},
};

/* the fids in use, found by number: the kernel's fids aren't small */
static struct {
	int	used;
	u32	fid;
	int	node;
	int	open;
} fids[Nfid];

static int
fidslot(u32 fid)
{
	for(int i = 0; i < Nfid; i++)
		if(fids[i].used && fids[i].fid == fid)
			return i;
	return -1;
}

/* a slot for a new fid, or -1 */
static int
newfid(u32 fid, int node)
{
	for(int i = 0; i < Nfid; i++)
		if(!fids[i].used){
			fids[i].used = 1;
			fids[i].fid = fid;
			fids[i].node = node;
			fids[i].open = 0;
			return i;
		}
	return -1;
}

static struct {
	u16	tag;
	int	node;
} pend[Npend];
static int npend;

static char wname[64] = "w", madename[64];
static uchar wdata[Datamax];
static int spid;		/* the first server, mounted at /n through most of it */
static long wlen;
static int nflush, nwrite, nversion;
static uchar mbuf[Msize], rbuf[Msize];
static char buf[Datamax];
static char hello[] = "hello, world\n";
extern void main(int, char**);

static long
biglen(void)
{
	return 20000;
}

static int
bigbyte(vlong i)
{
	return 'a' + i % 26;
}

static void
reply(int fd, Fcall *r)
{
	uint n;

	n = convS2M(r, rbuf, sizeof rbuf);
	if(n == 0 || write(fd, rbuf, n) != (long)n)
		exits("reply");
}

static void
rerror(int fd, Fcall *t, char *e)
{
	Fcall r;

	r.type = Rerror;
	r.tag = t->tag;
	r.ename = e;
	reply(fd, &r);
}

static Qid
qid(int n)
{
	Qid q;

	q.path = n;
	q.vers = n == Nw ? nwrite : 0;
	q.type = node[n].dir ? QTDIR : QTFILE;
	return q;
}

static char*
nodename(int n)
{
	if(n == Nw)
		return wname;
	if(n == Nmade)
		return madename;
	return node[n].name;
}

static long
nodelen(int n)
{
	switch(n){
	case Nhello:
		return strlen(hello);
	case Nbig:
		return biglen();
	case Nw:
	case Nmade:
		return wlen;
	}
	return 0;
}

static uint
nodestat(int n, uchar *p, uint np)
{
	Dir d;

	memset(&d, 0, sizeof d);
	d.qid = qid(n);
	d.mode = node[n].dir ? DMDIR|0555 : 0644;
	d.length = nodelen(n);
	d.name = nodename(n);
	d.uid = d.gid = d.muid = "torch";
	return convD2M(&d, p, np);
}

static int
child(int dir, char *name)
{
	if(strcmp(name, "..") == 0)
		return node[dir].parent;
	for(int i = 0; i < Nnode; i++)
		if(node[i].exists && i != Nroot && node[i].parent == dir && strcmp(nodename(i), name) == 0)
			return i;
	return -1;
}

/* the answer to a read of n: the bytes, in buf */
static long
readnode(int n, vlong off, long count)
{
	long len, k;

	switch(n){
	case Nhello:
	case Nw:
	case Nmade:
		len = nodelen(n);
		if(off >= len)
			return 0;
		k = len - off < count ? len - off : count;
		memmove(buf, n == Nhello ? (uchar*)hello + off : wdata + off, k);
		return k;
	case Nbig:
		for(k = 0; k < count && off + k < biglen(); k++)
			buf[k] = bigbyte(off + k);
		return k;
	case Nlog:
		snprint(buf, sizeof buf, "flushes %d writes %d pending %d\n", nflush, nwrite, npend);
		len = strlen(buf);
		if(off >= len)
			return 0;
		k = len - off < count ? len - off : count;
		memmove(buf, buf + off, k);
		return k;
	}
	return 0;
}

static long
readdir(int dir, vlong off, long count)
{
	long k;
	uint n;

	if(off > 0)
		return 0;	/* everything fits the first time */
	k = 0;
	for(int i = 0; i < Nnode; i++)
		if(node[i].exists && i != Nroot && node[i].parent == dir){
			n = nodestat(i, (uchar*)buf + k, count - k);
			if(n <= BIT16SZ)
				break;
			k += n;
		}
	return k;
}

static void
serve(int fd, int how)
{
	Fcall t, r;
	uchar st[512];
	int n, f, nn;
	Dir d;
	char strs[512];

	for(;;){
		n = read9pmsg(fd, mbuf, sizeof mbuf);
		if(n <= 0)
			exits(n < 0 ? "read9pmsg" : nil);
		if(convM2S(mbuf, n, &t) == 0)
			exits("convM2S");
		if(how == Sclose)
			exits(nil);
		memset(&r, 0, sizeof r);
		r.type = t.type + 1;
		r.tag = t.tag;
		f = t.type == Tversion || t.type == Tflush || t.type == Tattach ? 0 : fidslot(t.fid);
		if(f < 0){
			rerror(fd, &t, "unknown fid");
			continue;
		}
		switch(t.type){
		default:
			rerror(fd, &t, "bad request");
			continue;
		case Tversion:
			nversion++;
			r.msize = t.msize < Msize ? t.msize : Msize;
			r.version = how == Sbadversion ? "9P3000" : "9P2000";
			break;
		case Tattach:
			if(strcmp(t.aname, "nope") == 0){
				rerror(fd, &t, "no such tree");
				continue;
			}
			if(fidslot(t.fid) >= 0){
				rerror(fd, &t, "fid in use");
				continue;
			}
			if(newfid(t.fid, Nroot) < 0){
				rerror(fd, &t, "too many fids");
				continue;
			}
			r.qid = qid(Nroot);
			break;
		case Tflush:
			for(int i = 0; i < npend; i++)
				if(pend[i].tag == t.oldtag){
					if(pend[i].node == Nlate){
						/* answered just before the flush is: the read happened after all */
						Fcall rr;
						memset(&rr, 0, sizeof rr);
						rr.type = Rread;
						rr.tag = t.oldtag;
						rr.data = "late\n";
						rr.count = 5;
						reply(fd, &rr);
					}
					pend[i] = pend[--npend];
					nflush++;
					break;
				}
			break;
		case Twalk:
			if(t.newfid != t.fid && fidslot(t.newfid) >= 0){
				rerror(fd, &t, "fid in use");
				continue;
			}
			nn = fids[f].node;
			r.nwqid = 0;
			for(int i = 0; i < t.nwname; i++){
				int c = node[nn].dir ? child(nn, t.wname[i]) : -1;
				if(c < 0)
					break;
				nn = c;
				r.wqid[r.nwqid++] = qid(nn);
			}
			if(t.nwname > 0 && r.nwqid == 0){
				rerror(fd, &t, "file does not exist");
				continue;
			}
			if(r.nwqid == t.nwname){
				if(t.newfid == t.fid)
					fids[f].node = nn;
				else if(newfid(t.newfid, nn) < 0){
					rerror(fd, &t, "too many fids");
					continue;
				}
			}
			break;
		case Topen:
			nn = fids[f].node;
			if(nn == Nerr){
				rerror(fd, &t, "no you don't");
				continue;
			}
			if(node[nn].dir && (t.mode & 3) != OREAD){
				rerror(fd, &t, "is a directory");
				continue;
			}
			if((t.mode & OTRUNC) && (nn == Nw || nn == Nmade))
				wlen = 0;
			fids[f].open = 1;
			r.qid = qid(nn);
			r.iounit = 0;
			break;
		case Tcreate:
			if(fids[f].node != Nroot || node[Nmade].exists){
				rerror(fd, &t, "permission denied");
				continue;
			}
			snprint(madename, sizeof madename, "%s", t.name);
			node[Nmade].exists = 1;
			wlen = 0;
			fids[f].node = Nmade;
			fids[f].open = 1;
			r.qid = qid(Nmade);
			break;
		case Tread:
			nn = fids[f].node;
			if(!fids[f].open){
				rerror(fd, &t, "not open");
				continue;
			}
			if(nn == Nslow || nn == Nlate){
				if(npend >= Npend){
					rerror(fd, &t, "too many waiting");
					continue;
				}
				pend[npend].tag = t.tag;
				pend[npend].node = nn;
				npend++;
				continue;	/* answered by a flush */
			}
			if(nn == Nbad){
				/* more than was asked for */
				memset(buf, 'x', t.count + 10);
				r.data = buf;
				r.count = t.count + 10;
				break;
			}
			if(t.count > Msize - IOHDRSZ)
				t.count = Msize - IOHDRSZ;
			r.count = node[nn].dir ? readdir(nn, t.offset, t.count) : readnode(nn, t.offset, t.count);
			r.data = buf;
			break;
		case Twrite:
			nn = fids[f].node;
			if(nn != Nw && nn != Nmade){
				rerror(fd, &t, "permission denied");
				continue;
			}
			nwrite++;
			if(t.offset + t.count > Datamax){
				rerror(fd, &t, "file too big");
				continue;
			}
			memmove(wdata + t.offset, t.data, t.count);
			if(t.offset + t.count > wlen)
				wlen = t.offset + t.count;
			r.count = t.count;
			break;
		case Tclunk:
			fids[f].used = 0;
			break;
		case Tremove:
			nn = fids[f].node;
			fids[f].used = 0;
			if(nn != Nmade){
				rerror(fd, &t, "permission denied");
				continue;
			}
			node[Nmade].exists = 0;
			break;
		case Tstat:
			nn = fids[f].node;
			r.nstat = nodestat(nn, st, sizeof st);
			r.stat = st;
			if(nn == Nbadstat)
				st[0]++;	/* the record's size says one more than it has */
			break;
		case Twstat:
			nn = fids[f].node;
			if(convM2D(t.stat, t.nstat, &d, strs) == 0){
				rerror(fd, &t, "bad stat");
				continue;
			}
			if(nn != Nw){
				rerror(fd, &t, "permission denied");
				continue;
			}
			if(d.name[0] != 0)
				snprint(wname, sizeof wname, "%s", d.name);
			break;
		}
		reply(fd, &r);
	}
}

/* a server of the kind asked for on a new pipe: the client's end, and the server's pid in *pid */
static int
server(int how, int *pid)
{
	int p[2];

	if(pipe(p) < 0)
		sysfatal("pipe: %r");
	switch(*pid = rfork(RFPROC|RFFDG|RFNOTEG)){
	case -1:
		sysfatal("rfork: %r");
	case 0:
		close(p[0]);
		serve(p[1], how);
		exits(nil);
	}
	close(p[1]);
	return p[0];
}

/* the next child's end: its status, or "" for success */
static char*
waitfor(int pid)
{
	static char msg[512];
	char *p;
	int n;

	n = await(msg, sizeof msg - 1);
	if(n < 0){
		snprint(msg, sizeof msg, "await: %r");
		return msg;
	}
	msg[n] = 0;
	if(atoi(msg) != pid)
		print("waitfor: wanted %d, got %s\n", pid, msg);
	p = msg;
	for(int f = 0; f < 4 && *p != 0; f++){
		while(*p != ' ' && *p != 0)
			p++;
		while(*p == ' ')
			p++;
	}
	return p;
}

static char*
readfile(char *name)
{
	static char s[512];
	long n;
	int fd;

	if((fd = open(name, OREAD)) < 0){
		snprint(s, sizeof s, "open: %r");
		return s;
	}
	n = read(fd, s, sizeof s - 1);
	close(fd);
	if(n < 0){
		snprint(s, sizeof s, "read: %r");
		return s;
	}
	s[n] = 0;
	if(n > 0 && s[n-1] == '\n')
		s[n-1] = 0;
	return s;
}

/* the names in a directory, sorted, on one line */
static char*
list(char *name)
{
	static char s[1024];
	Dir *d, t;
	long n;
	int fd;

	s[0] = 0;
	if((fd = open(name, OREAD)) < 0){
		snprint(s, sizeof s, "%r");
		return s;
	}
	n = dirread(fd, &d);
	close(fd);
	if(n < 0){
		snprint(s, sizeof s, "dirread: %r");
		return s;
	}
	for(long i = 0; i < n; i++)
		for(long j = i + 1; j < n; j++)
			if(strcmp(d[j].name, d[i].name) < 0){
				t = d[i];
				d[i] = d[j];
				d[j] = t;
			}
	for(long i = 0; i < n; i++){
		if(i > 0)
			strcat(s, " ");
		strcat(s, d[i].name);
	}
	free(d);
	return s;
}

/* wait until the server's log says it has this many requests waiting */
static void
pending(int n)
{
	char want[32];

	snprint(want, sizeof want, "pending %d", n);
	for(int i = 0; i < 500; i++){
		if(strstr(readfile("/n/log"), want) != nil)
			return;
		sleep(10);
	}
	print("pending: never %d: %s\n", n, readfile("/n/log"));
}

static void
nop(void *u, char *note)
{
	USED(u);
	USED(note);
	noted(NCONT);
}

/* a child that reads name and ends with what it got */
static int
reader(char *name, int catch)
{
	char s[64], b[64];
	long n;
	int pid, fd;

	switch(pid = rfork(RFPROC|RFFDG)){
	case -1:
		sysfatal("rfork: %r");
	case 0:
		if(catch)
			notify(nop);
		fd = open(name, OREAD);
		n = read(fd, b, sizeof b - 1);
		if(n < 0)
			snprint(s, sizeof s, "read: %r");
		else{
			b[n] = 0;
			if(n > 0 && b[n-1] == '\n')
				b[n-1] = 0;
			snprint(s, sizeof s, "read %ld: %s", n, b);
		}
		exits(s);
	}
	return pid;
}

static void
basics(void)
{
	char vers[32];
	Dir d;
	long n;
	int fd, ok;

	fd = server(Sgood, &spid);
	n = fversion(fd, 0, strcpy(vers, "9P2000"), sizeof vers);
	print("fversion: %ld %.*s\n", n, (int)(n > 0 ? n : 0), vers);
	print("mount: %d\n", mount(fd, -1, "/n", MREPL|MCREATE, ""));
	close(fd);
	print("ls /n: %s\n", list("/n"));
	print("ls /n/sub: %s\n", list("/n/sub"));
	print("cat /n/hello: %s\n", readfile("/n/hello"));
	print("cat /n/sub/../hello: %s\n", readfile("/n/sub/../hello"));
	if(dirstat("/n/big", &d) == 0)
		print("stat /n/big: %s length %lld mode %#o type %c\n", d.name, d.length, d.mode, d.type);
	if(dirstat("/n", &d) == 0)
		print("stat /n: mode %#o qid type %#x\n", d.mode, d.qid.type);

	/* 20000 bytes: more than one message holds, so the kernel reads in pieces */
	fd = open("/n/big", OREAD);
	n = read(fd, buf, sizeof buf);
	ok = n == biglen();
	for(long i = 0; ok && i < n; i++)
		ok = buf[i] == bigbyte(i);
	print("read /n/big whole: %ld bytes, %s\n", n, ok ? "right" : "wrong");
	print("read at its end: %ld\n", read(fd, buf, sizeof buf));
	print("seek to 9000: %lld; ", seek(fd, 9000, 0));
	n = read(fd, buf, 5);
	print("5 bytes: %.*s (%c%c%c%c%c)\n", (int)n, buf,
		bigbyte(9000), bigbyte(9001), bigbyte(9002), bigbyte(9003), bigbyte(9004));
	print("seek from the end: %lld\n", seek(fd, -3, 2));
	n = pread(fd, buf, 3, 19997);
	print("pread the last 3: %.*s\n", (int)n, buf);
	fd2path(fd, buf, sizeof buf);
	print("fd2path: %s\n", buf);
	close(fd);

	/* writes: one in pieces, then a create through the -c mount */
	fd = open("/n/w", OWRITE|OTRUNC);
	for(long i = 0; i < 20000; i++)
		buf[i] = 'A' + i % 7;
	n = write(fd, buf, 20000);
	print("write 20000 to /n/w: %ld, %s\n", n, readfile("/n/log"));
	close(fd);
	if(dirstat("/n/w", &d) == 0)
		print("stat /n/w: length %lld vers %u\n", d.length, d.qid.vers);
	fd = create("/n/made", ORDWR, 0644);
	print("create /n/made: %s\n", fd >= 0 ? "ok" : "failed");
	write(fd, "made here\n", 10);
	close(fd);
	print("cat /n/made: %s\n", readfile("/n/made"));
	print("create again: %d %r\n", create("/n/other", OWRITE, 0644));
	print("remove /n/made: %d; ls /n: %s\n", remove("/n/made"), list("/n"));
	print("remove /n/hello: %d %r\n", remove("/n/hello"));

	/* wstat: a rename */
	nulldir(&d);
	d.name = "renamed";
	print("wstat /n/w: %d; ls /n: %s\n", dirwstat("/n/w", &d), list("/n"));
	nulldir(&d);
	d.name = "w";
	dirwstat("/n/renamed", &d);
}

static void
errors(void)
{
	Dir d;
	int fd;

	print("open /n/nonesuch: %d %r\n", open("/n/nonesuch", OREAD));
	print("open /n/err: %d %r\n", open("/n/err", OREAD));
	print("open /n/sub to write: %d %r\n", open("/n/sub", OWRITE));
	fd = open("/n/bad", OREAD);
	print("read /n/bad: %ld %r\n", read(fd, buf, 10));
	close(fd);
	print("stat /n/badstat: %d %r\n", dirstat("/n/badstat", &d));
	print("write /n/hello: %ld %r\n", write(fd = open("/n/hello", OWRITE), "x", 1));
	close(fd);
	print("cat /n/hello still: %s\n", readfile("/n/hello"));
}

/* requests outstanding at once, an interrupt, a kill */
static void
flushes(void)
{
	int a, b, c;

	/* an interrupted read: flushed, and the read fails */
	a = reader("/n/slow", 1);
	pending(1);
	postnote(PNPROC, a, "interrupt");
	print("interrupted reader: %s\n", waitfor(a));
	print("log: %s\n", readfile("/n/log"));

	/* the server answers just before the flush: the read did happen */
	a = reader("/n/late", 1);
	pending(1);
	postnote(PNPROC, a, "interrupt");
	print("interrupted, answered first: %s\n", waitfor(a));

	/* two waiting while a third is answered: a slow request holds up nothing else */
	a = reader("/n/slow", 0);
	b = reader("/n/slow", 0);
	pending(2);
	c = reader("/n/hello", 0);
	print("a third reader, with two waiting: %s\n", waitfor(c));

	/* killed while waiting: their requests are flushed for them, and the connection goes on */
	postnote(PNPROC, a, "kill");
	print("killed: %s\n", waitfor(a));
	postnote(PNPROC, b, "kill");
	print("killed: %s\n", waitfor(b));
	pending(0);
	print("log: %s\n", readfile("/n/log"));
	print("cat /n/hello after: %s\n", readfile("/n/hello"));
}

/* /proc/n/ns has the mount, as a mount command */
static void
ns(void)
{
	char name[64], *s, *e;

	snprint(name, sizeof name, "/proc/%d/ns", getpid());
	s = readfile(name);
	for(; (e = strchr(s, '\n')) != nil || *s != 0; s = e + 1){
		if(e != nil)
			*e = 0;
		if(strncmp(s, "mount", 5) == 0)
			print("ns: %s\n", s);
		if(e == nil)
			break;
	}
}

static void
ends(void)
{
	int fd, pid;

	/* unmounted: the last reference to the connection goes, and the server reads its end */
	print("unmount /n: %d\n", unmount(nil, "/n"));
	print("the server: %s\n", waitfor(spid));
	print("ls /n: %s\n", list("/n"));

	/* a server killed: what's mounted of it is hung up */
	fd = server(Sgood, &pid);
	print("mount: %d\n", mount(fd, -1, "/n", MREPL, ""));
	close(fd);
	print("cat /n/hello: %s\n", readfile("/n/hello"));
	fd = open("/n/hello", OREAD);
	postnote(PNPROC, pid, "kill");
	print("the server killed: %s\n", waitfor(pid));
	print("read: %ld %r\n", read(fd, buf, 10));
	close(fd);
	print("ls /n: %s\n", list("/n"));
	print("unmount: %d\n", unmount(nil, "/n"));

	/* a union: the server's files after /n's own */
	bind("/lib", "/n", MREPL);
	fd = server(Sgood, &pid);
	print("mount -a: %d\n", mount(fd, -1, "/n", MAFTER, ""));
	close(fd);
	print("ls /n: %s\n", list("/n"));
	print("cat /n/hello: %s\n", readfile("/n/hello"));
	print("create in the union: %d %r\n", create("/n/u", OWRITE, 0644));
	ns();
	unmount(nil, "/n");
	print("the server: %s\n", waitfor(pid));
}

static void
refusals(void)
{
	int fd, pid;

	fd = open("/lib/motd", OREAD);
	print("mount a file open to read: %d %r\n", mount(fd, -1, "/n", MREPL, ""));
	close(fd);
	print("mount fd 99: %d %r\n", mount(99, -1, "/n", MREPL, ""));
	fd = server(Sgood, &pid);
	print("mount with an afd: %d %r\n", mount(fd, 3, "/n", MREPL, ""));
	print("mount on /nonesuch: %d %r\n", mount(fd, -1, "/nonesuch", MREPL, ""));
	print("mount with bad flags: %d %r\n", mount(fd, -1, "/n", 3, ""));
	print("attach refused: %d %r\n", mount(fd, -1, "/n", MREPL, "nope"));
	print("then a good attach on the same connection: %d; ", mount(fd, -1, "/n", MREPL, ""));
	print("%s\n", readfile("/n/hello"));
	print("and a second, after it: %d; ls /n: %s\n", mount(fd, -1, "/n", MAFTER, "two"), list("/n"));
	ns();
	close(fd);
	unmount(nil, "/n");
	print("the server: %s\n", waitfor(pid));

	fd = server(Sbadversion, &pid);
	print("a server of another version: %d %r\n", mount(fd, -1, "/n", MREPL, ""));
	close(fd);
	print("it ended: %s\n", waitfor(pid));
	fd = server(Sclose, &pid);
	print("a server that hangs up: %d %r\n", mount(fd, -1, "/n", MREPL, ""));
	close(fd);
	print("it ended: %s\n", waitfor(pid));
	if(rfork(RFPROC|RFNAMEG|RFFDG) == 0){
		rfork(RFNOMNT);
		fd = server(Sgood, &pid);
		print("mount after RFNOMNT: %d %r\n", mount(fd, -1, "/n", MREPL, ""));
		close(fd);
		waitfor(pid);
		exits(nil);
	}
	waitpid();
}

void
main(int argc, char **argv)
{
	USED(argc);
	USED(argv);
	print("mcalls: basics\n");
	basics();
	print("mcalls: errors\n");
	errors();
	print("mcalls: flushes\n");
	flushes();
	ns();
	print("mcalls: ends\n");
	ends();
	print("mcalls: refusals\n");
	refusals();
	print("mcalls: done\n");
	exits(nil);
}
