#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>
#include <ip.h>

/*
 * dns: the resolver (docs/network.md, "Names"; dns(4)), on lib9p: a file,
 * dns, to which a name and what's wanted of it are written ("torch.test ip",
 * "192.0.2.1 ptr") and from which the answers are read, one to a read:
 *
 *	torch.test ip 192.0.2.1
 *
 * It asks the servers /net/ndb says there are (dns=), which do the looking;
 * what they say is kept for as long as they say it's good. A name with no
 * dot in it is of the network's own domain (dnsdomain=). RFC 1035; answers
 * too long for a datagram are asked for again by TCP.
 *
 *	dns [-s name] [-m mtpt] [-x server]
 *
 * It's posted as /srv/dns and mounted after what's at /net, unless told
 * otherwise. -x asks that server (10.0.2.3, or 10.0.2.2!5353) instead.
 */

enum {
	Qroot	= 0,
	Qdns	= 1,

	Maxmsg	= 4096,
	Hdrlen	= 12,
	Maxcache = 512,
	Maxserver = 4,
	Tries	= 3,		/* of every server */
	Firstms	= 1000,		/* for the first answer; then twice as long */
};

typedef struct Ans Ans;
struct Ans {
	Dnsans	d;
	vlong	expire;		/* seconds since 1970 */
	Ans	*next;
};

typedef struct Query Query;
struct Query {
	char	what[8];
	char	asked[Dnsname+1];
	Dnsans	*a;
	int	next;
};

static Ans *cache;		/* newest first */
static int ncache;
static char *fixedserver;

static void
usage(void)
{
	fprint(2, "usage: dns [-s name] [-m mtpt] [-x server]\n");
	exits("usage");
}

static void
onnote(void *u, char *note)
{
	USED(u);
	noted(strcmp(note, "alarm") == 0 || strcmp(note, "flush") == 0 ? NCONT : NDFLT);
}

static int
randid(void)
{
	uchar b[2];
	int fd;

	fd = open("/dev/random", OREAD);
	if(fd < 0 || read(fd, b, 2) != 2)
		hnputs(b, nsec() >> 10);
	if(fd >= 0)
		close(fd);
	return nhgets(b);
}

static int
bytcp(char *server, uchar *q, int n, int id, Dnsans *a)
{
	uchar *m;
	int fd, len, k, done, r;

	r = -1;
	m = malloc(65536);
	if(m == nil)
		return -1;
	alarm(10*1000);
	if((fd = dial(netmkaddr(server, "tcp", nil), nil, nil, nil)) >= 0){
		hnputs(m, n);
		memmove(m+2, q, n);
		if(write(fd, m, n+2) == n+2){
			len = 2;
			for(done = 0; done < 2 && (k = read(fd, m+done, 2-done)) > 0; done += k)
				;
			if(done == 2){
				len = nhgets(m);
				for(done = 0; done < len && (k = read(fd, m+done, len-done)) > 0; done += k)
					;
				if(done == len)
					r = dnsparse(m, len, id, a);
			}
		}
		close(fd);
	}
	alarm(0);
	free(m);
	return r == 0 ? 0 : -1;
}

/* ask server for a's name: 0 when a has the answer */
static int
ask(char *server, Dnsans *a, int ms)
{
	uchar q[Hdrlen + Dnsname + 8], m[Maxmsg];
	vlong end;
	int fd, n, k, id, r;

	id = randid();
	n = dnsquestion(q, id, a->name, a->type);
	if(n < 0)
		return -1;
	/* a port nobody could guess, each time: the kernel's choice */
	if((fd = dial(netmkaddr(server, "udp", nil), nil, nil, nil)) < 0)
		return -1;
	r = -1;
	if(write(fd, q, n) == n){
		end = nsec() + ms*1000000LL;
		while(r < 0 && (ms = (end - nsec())/1000000) > 0){
			alarm(ms);
			k = read(fd, m, sizeof m);
			alarm(0);
			if(k < 0)
				break;
			r = dnsparse(m, k, id, a);
		}
	}
	close(fd);
	if(r == 1)
		r = bytcp(server, q, n, id, a);
	return r;
}

/* where to ask: how many of them */
static int
servers(char s[][Ipaddrlen+8], char *domain, int ndomain)
{
	static char *files[] = {"/net/ndb", nil};
	Ndbtuple *t, *u;
	char *d;
	Ndb *db;
	int n, at;

	n = 0;
	domain[0] = 0;
	if((db = ndbopen(files)) != nil){
		at = 0;
		while((t = ndbsearch(db, &at, "ip", nil)) != nil){
			for(u = t; u != nil; u = u->next)
				if(strcmp(u->attr, "dns") == 0 && n < Maxserver && strlen(u->val) < Ipaddrlen)
					snprint(s[n++], Ipaddrlen+8, "%s!53", u->val);
			if((d = ndbget(t, "dnsdomain")) != nil)
				strecpy(domain, domain + ndomain, d);
		}
		ndbclose(db);
	}
	if(fixedserver != nil){
		snprint(s[0], Ipaddrlen+8, "%s%s", fixedserver, strchr(fixedserver, '!') != nil ? "" : "!53");
		n = 1;
	}
	return n;
}

/* the server's lock held: what's known of it, still good, or nil */
static Ans*
lookup(char *name, int type)
{
	Ans *a, **l;
	vlong now;

	now = time(nil);
	for(l = &cache; (a = *l) != nil; ){
		if(a->expire <= now){
			*l = a->next;
			free(a);
			ncache--;
			continue;
		}
		if(a->d.type == type && dnssame(a->d.name, name))
			return a;
		l = &a->next;
	}
	return nil;
}

static void
remember(Dnsans *d)
{
	Ans *c, **l;

	if(d->ttl == 0 || lookup(d->name, d->type) != nil || (c = malloc(sizeof *c)) == nil)
		return;
	c->d = *d;
	c->expire = time(nil) + d->ttl;
	c->next = cache;
	cache = c;
	if(++ncache > Maxcache){
		for(l = &cache; (*l)->next != nil; l = &(*l)->next)
			;
		free(*l);
		*l = nil;
		ncache--;
	}
}

/* a->name and type, wanted: nil, or an error (in err) */
static char*
resolve(Srv *s, Dnsans *a, char *err)
{
	char srv[Maxserver][Ipaddrlen+8], domain[Dnsname+1];
	int n, i, j;
	Ans *c;

	srvlock(s);
	n = servers(srv, domain, sizeof domain);
	if(a->type == Dnsa && strchr(a->name, '.') == nil && domain[0] != 0 && strlen(a->name) + strlen(domain) + 2 < sizeof a->name){
		strcat(a->name, ".");
		strcat(a->name, domain);
	}
	if((c = lookup(a->name, a->type)) != nil){
		*a = c->d;
		srvunlock(s);
		goto have;
	}
	srvunlock(s);
	if(n == 0)
		return "no name server is known";
	for(i = 0; i < Tries; i++)
		for(j = 0; j < n; j++)
			if(ask(srv[j], a, Firstms << i) == 0)
				goto found;
	snprint(err, ERRMAX, "no answer about %s", a->name);
	return err;
found:
	srvlock(s);
	remember(a);
	srvunlock(s);
have:
	if(a->none){
		snprint(err, ERRMAX, "no such name: %s", a->name);
		return err;
	}
	return nil;
}

static void
fsattach(Req *r)
{
	r->ofcall.qid = (Qid){Qroot, 0, QTDIR};
	respond(r, nil);
}

static char*
fsclone(Fid *old, Fid *new)
{
	USED(old);
	new->aux = nil;
	return nil;
}

static char*
fswalk1(Fid *fid, char *name, Qid *qid)
{
	if(!(fid->qid.type & QTDIR))
		return "not a directory";
	if(strcmp(name, "..") == 0)
		*qid = (Qid){Qroot, 0, QTDIR};
	else if(strcmp(name, "dns") == 0)
		*qid = (Qid){Qdns, 0, QTFILE};
	else
		return "file does not exist";
	return nil;
}

static void
freequery(Query *q)
{
	if(q == nil)
		return;
	free(q->a);
	free(q);
}

static void
fsdestroyfid(Fid *fid)
{
	freequery(fid->aux);
}

static void
fillstat(Dir *d, int q)
{
	memset(d, 0, sizeof *d);
	d->qid = (Qid){q, 0, q == Qroot ? QTDIR : QTFILE};
	d->mode = q == Qroot ? DMDIR|0555 : 0666;
	d->atime = d->mtime = time(nil);
	d->name = q == Qroot ? "/" : "dns";
	d->uid = d->gid = d->muid = "torch";
}

static int
dirgen(int n, Dir *d, void *aux)
{
	USED(aux);
	if(n > 0)
		return -1;
	fillstat(d, Qdns);
	return 0;
}

static void
fsread(Req *r)
{
	char line[2*Dnsname+16];
	Query *q;
	long n;

	if(r->fid->qid.path == Qroot){
		dirread9p(r, dirgen, nil);
		respond(r, nil);
		return;
	}
	q = r->fid->aux;
	if(r->ifcall.offset == 0 && q != nil)
		q->next = 0;
	if(q == nil || q->next >= q->a->n){
		r->ofcall.count = 0;
		respond(r, nil);
		return;
	}
	n = snprint(line, sizeof line, "%s %s %s", q->asked, q->what, q->a->val[q->next++]);
	if(n > (long)r->ifcall.count)
		n = r->ifcall.count;
	memmove(r->ofcall.data, line, n);
	r->ofcall.count = n;
	respond(r, nil);
}

static char*
dowrite(Req *r, char *err)
{
	char str[Dnsname+32], *f[3], *e;
	Query *q;
	u32 ip;
	Srv *s;
	int n;

	s = r->srv;
	notify(onnote);
	memmove(str, r->ifcall.data, r->ifcall.count);
	str[r->ifcall.count] = 0;
	n = getfields(str, f, nelem(f), 1, " \t\n");
	if(n < 1 || n > 2)
		return "name [ip|ptr|cname]";
	if(n == 1)
		f[1] = "ip";
	if(strlen(f[0]) > Dnsname - 16 || (strcmp(f[1], "ip") != 0 && strcmp(f[1], "ptr") != 0 && strcmp(f[1], "cname") != 0))
		return "name [ip|ptr|cname]";
	q = mallocz(sizeof *q, 1);
	if(q == nil || (q->a = mallocz(sizeof *q->a, 1)) == nil){
		free(q);
		return "out of memory";
	}
	strcpy(q->what, f[1]);
	strcpy(q->asked, f[0]);
	q->a->type = strcmp(f[1], "ip") == 0 ? Dnsa : strcmp(f[1], "ptr") == 0 ? Dnsptr : Dnscname;
	strcpy(q->a->name, f[0]);
	n = strlen(q->a->name);
	if(n > 0 && q->a->name[n-1] == '.')
		q->a->name[n-1] = 0;
	if(q->a->type == Dnsptr && parseaddr(f[0], &ip) == 0)
		snprint(q->a->name, sizeof q->a->name, "%u.%u.%u.%u.in-addr.arpa", ip & 0xff, ip>>8 & 0xff, ip>>16 & 0xff, ip>>24);
	if(q->a->type == Dnsa && parseaddr(f[0], &ip) == 0){
		strcpy(q->a->val[0], f[0]);
		q->a->n = 1;
		e = nil;
	}else
		e = resolve(s, q->a, err);
	if(e != nil){
		freequery(q);
		return e;
	}
	srvlock(s);
	freequery(r->fid->aux);
	r->fid->aux = q;
	r->ofcall.count = r->ifcall.count;
	srvunlock(s);
	return nil;
}

static void
fswrite(Req *r)
{
	if(r->fid->qid.path != Qdns){
		respond(r, "permission denied");
		return;
	}
	if(r->ifcall.count >= Dnsname){
		respond(r, "query too long");
		return;
	}
	srvwork(r, dowrite);
}

static void
fsstat(Req *r)
{
	fillstat(&r->d, r->fid->qid.path);
	respond(r, nil);
}

static Srv fs = {
	.attach = fsattach,
	.clone = fsclone,
	.walk1 = fswalk1,
	.read = fsread,
	.write = fswrite,
	.stat = fsstat,
	.destroyfid = fsdestroyfid,
};

void
main(int argc, char **argv)
{
	char *name, *mtpt;

	argv0 = "dns";
	name = "dns";
	mtpt = "/net";
	ARGBEGIN{
	case 's':
		name = EARGF(usage());
		mtpt = nil;
		break;
	case 'm':
		mtpt = EARGF(usage());
		break;
	case 'x':
		fixedserver = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	if(argc != 0)
		usage();
	postmountsrv(&fs, name, mtpt, MAFTER);
	exits(nil);
}
