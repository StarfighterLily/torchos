#include <u.h>
#include <libc.h>

/*
 * Calls, Plan 9's way (docs/network.md, "Connections"; dial(2)). A dial
 * string is [network!]address[!service]: the connection server, /net/cs,
 * turns one into the clone files and addresses to try, in order. Without
 * one, numbers still work: tcp!10.0.2.2!80.
 */

enum {
	Nname	= 128,
	Nline	= 256,
};

typedef struct Ds Ds;
struct Ds {
	char	buf[Nname];
	char	*netdir;	/* /net */
	char	*proto;
	char	*rem;		/* address[!service] */
};

/* the parts of a dial string: -1 if it makes no sense */
static int
parse(char *str, Ds *ds)
{
	char *p, *q;

	if(strlen(str) >= sizeof ds->buf){
		werrstr("dial string too long");
		return -1;
	}
	strcpy(ds->buf, str);
	ds->netdir = "/net";
	p = strchr(ds->buf, '!');
	if(p == nil){
		ds->proto = "net";
		ds->rem = ds->buf;
		return 0;
	}
	*p++ = 0;
	ds->rem = p;
	ds->proto = ds->buf;
	/* /net.alt/tcp!...: another machine's network, say */
	if(*ds->buf == '/' && (q = strrchr(ds->buf, '/')) != ds->buf){
		*q++ = 0;
		ds->netdir = ds->buf;
		ds->proto = q;
	}
	return 0;
}

/* name as a network address: def's network and service for those it hasn't */
char*
netmkaddr(char *linear, char *defnet, char *defsrv)
{
	static char addr[Nname];
	char *p;

	p = strchr(linear, '!');
	if(p == nil){
		if(defnet == nil)
			snprint(addr, sizeof addr, defsrv != nil ? "net!%s!%s" : "net!%s", linear, defsrv);
		else if(defsrv != nil)
			snprint(addr, sizeof addr, "%s!%s!%s", defnet, linear, defsrv);
		else
			snprint(addr, sizeof addr, "%s!%s", defnet, linear);
		return addr;
	}
	if(strchr(p+1, '!') == nil && defnet != nil && memchr(linear, '.', p - linear) != nil && *linear != '/')
		snprint(addr, sizeof addr, "%s!%s", defnet, linear);	/* 10.0.2.2!80: no network has a . in its name */
	else if(strchr(p+1, '!') != nil || defsrv == nil)
		snprint(addr, sizeof addr, "%s", linear);
	else
		snprint(addr, sizeof addr, "%s!%s", linear, defsrv);
	return addr;
}

/*
 * Open clone and write "verb addr" to its ctl: the ctl's fd, and the
 * conversation's directory in dir, or -1.
 */
static int
call(char *clone, char *verb, char *addr, char *dir)
{
	char num[16], msg[Nline], *p;
	int cfd, n;

	if((cfd = open(clone, ORDWR)) < 0)
		return -1;
	n = read(cfd, num, sizeof num - 1);
	if(n <= 0){
		close(cfd);
		return -1;
	}
	num[n] = 0;
	if(dir != nil){
		snprint(dir, Netdirlen, "%s", clone);
		p = strrchr(dir, '/');
		if(p == nil)
			p = dir;
		snprint(p, Netdirlen - (p - dir), "/%s", num);
	}
	n = snprint(msg, sizeof msg, "%s %s", verb, addr);
	if(write(cfd, msg, n) != n){
		close(cfd);
		return -1;
	}
	return cfd;
}

/* the connection: its data, with its ctl in *cfdp if asked for, and its directory in dir */
static int
connect(char *clone, char *addr, char *dir, int *cfdp)
{
	char d[Netdirlen], name[Netdirlen+8];
	int cfd, fd;

	if((cfd = call(clone, "connect", addr, d)) < 0)
		return -1;
	snprint(name, sizeof name, "%s/data", d);
	if((fd = open(name, ORDWR)) < 0){
		close(cfd);
		return -1;
	}
	if(dir != nil)
		snprint(dir, Netdirlen, "%s", d);
	if(cfdp != nil)
		*cfdp = cfd;
	else
		close(cfd);
	return fd;
}

/* ask cs for what str means: an fd to read the answers from, a line each, or -1; *nocs if there's none to ask */
static int
askcs(Ds *ds, char *str, int *nocs)
{
	char name[Nname+8];
	int fd;

	snprint(name, sizeof name, "%s/cs", ds->netdir);
	*nocs = 0;
	if((fd = open(name, ORDWR)) < 0){
		*nocs = 1;
		return -1;
	}
	if(write(fd, str, strlen(str)) < 0){
		close(fd);
		return -1;
	}
	seek(fd, 0, 0);
	return fd;
}

static void
withlocal(char *buf, int n, char *addr, char *local)
{
	if(local != nil)
		snprint(buf, n, "%s %s", addr, local);
	else
		snprint(buf, n, "%s", addr);
}

int
dial(char *str, char *local, char *dir, int *cfdp)
{
	char line[Nline], clone[Nname+16], err[ERRMAX], addr[Nline], *p;
	int fd, cs, n, nocs;
	Ds ds;

	if(parse(str, &ds) < 0)
		return -1;
	cs = askcs(&ds, str, &nocs);
	if(cs < 0 && !nocs)
		return -1;
	if(cs < 0){
		if(strcmp(ds.proto, "net") == 0)
			ds.proto = "tcp";
		snprint(clone, sizeof clone, "%s/%s/clone", ds.netdir, ds.proto);
		withlocal(addr, sizeof addr, ds.rem, local);
		return connect(clone, addr, dir, cfdp);
	}
	snprint(err, sizeof err, "no address for %s", str);
	fd = -1;
	while(fd < 0 && (n = read(cs, line, sizeof line - 1)) > 0){
		line[n] = 0;
		if((p = strchr(line, '\n')) != nil)
			*p = 0;
		if((p = strchr(line, ' ')) == nil)
			continue;
		*p++ = 0;
		withlocal(addr, sizeof addr, p, local);
		if((fd = connect(line, addr, dir, cfdp)) < 0)
			errstr(err, sizeof err);
		else
			break;
	}
	close(cs);
	if(fd < 0)
		errstr(err, sizeof err);
	return fd;
}

/* a service of any machine's is this one's port for it: what announce writes, and where */
static int
translate(Ds *ds, char *str, char *clone, int nclone, char *addr, int naddr)
{
	char line[Nline], *p;
	int cs, n, nocs;

	if(strcmp(ds->proto, "net") == 0)
		ds->proto = "tcp";
	snprint(clone, nclone, "%s/%s/clone", ds->netdir, ds->proto);
	snprint(addr, naddr, "%s", ds->rem);
	for(p = strrchr(ds->rem, '!'), p = p != nil ? p+1 : ds->rem; *p >= '0' && *p <= '9'; p++)
		;
	if(*p == 0)
		return 0;		/* numbers */
	cs = askcs(ds, str, &nocs);
	if(cs < 0)
		return -1;
	n = read(cs, line, sizeof line - 1);
	close(cs);
	if(n <= 0)
		return -1;
	line[n] = 0;
	if((p = strchr(line, '\n')) != nil)
		*p = 0;
	if((p = strchr(line, ' ')) == nil)
		return -1;
	*p++ = 0;
	snprint(clone, nclone, "%s", line);
	snprint(addr, naddr, "%s", p);
	return 0;
}

int
announce(char *str, char *dir)
{
	char clone[Nline], addr[Nline];
	Ds ds;

	if(parse(str, &ds) < 0 || translate(&ds, str, clone, sizeof clone, addr, sizeof addr) < 0)
		return -1;
	return call(clone, "announce", addr, dir);
}

int
listen(char *dir, char *newdir)
{
	char name[Netdirlen+8], num[16], *p;
	int fd, n;

	snprint(name, sizeof name, "%s/listen", dir);
	if((fd = open(name, ORDWR)) < 0)
		return -1;
	n = read(fd, num, sizeof num - 1);
	if(n <= 0){
		close(fd);
		return -1;
	}
	num[n] = 0;
	snprint(newdir, Netdirlen, "%s", dir);
	if((p = strrchr(newdir, '/')) != nil)
		snprint(p, Netdirlen - (p - newdir), "/%s", num);
	return fd;
}

int
accept(int cfd, char *dir)
{
	char name[Netdirlen+8];

	USED(cfd);
	snprint(name, sizeof name, "%s/data", dir);
	return open(name, ORDWR);
}

int
hangup(int cfd)
{
	return write(cfd, "hangup", 6) == 6 ? 0 : -1;
}
