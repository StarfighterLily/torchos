#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>
#include <ip.h>

/*
 * cs: the connection server (docs/network.md, "Names"; cs(4)), on lib9p:
 * a file, cs, to which a dial string is written and from which the ways to
 * dial it are read, one to a read:
 *
 *	tcp!torch.test!http	/net/tcp/clone 192.0.2.1!80
 *
 * A machine's name is looked for in /lib/ndb/local and what DHCP said
 * (/net/ndb), then by dns; a service's in /lib/ndb/common. Each is read
 * again when it's changed. A name that's the address of neither kind is
 * as it's written; * stays *, to announce. $attr is the value of attr in
 * /net/ndb ($dns, say). With network net, every network is tried.
 *
 *	cs [-s name] [-m mtpt]
 *
 * It's posted as /srv/cs and mounted after what's at /net, unless told
 * otherwise. Each query has a process of its own while dns is asked, so
 * that one name nobody answers for holds up no others.
 */

enum {
	Maxquery = 256,
	Maxans	= 16,
	Anslen	= 64,
	Qroot	= 0,
	Qcs	= 1,
};

typedef struct Query Query;
struct Query {
	int	ref;		/* the fid's, and that of a write being worked on */
	int	n;
	int	next;		/* to be read */
	char	ans[Maxans][Anslen];
};

static char *files[] = {"/lib/ndb/local", "/lib/ndb/common", "/net/ndb", nil};
static Ndb *db;
static Qid vers[3];
static vlong lens[3];
static char netdir[] = "/net";

static void
usage(void)
{
	fprint(2, "usage: cs [-s name] [-m mtpt]\n");
	exits("usage");
}

/* the database, read again if a file of it has changed; the server's lock is held */
static void
refresh(void)
{
	Ndb *new;
	Dir d;
	int i, changed;

	changed = db == nil;
	for(i = 0; files[i] != nil; i++){
		if(dirstat(files[i], &d) < 0){
			memset(&d, 0, sizeof d);
			d.qid.path = ~0ULL;
		}
		if(d.qid.path != vers[i].path || d.qid.vers != vers[i].vers || d.length != lens[i])
			changed = 1;
		vers[i] = d.qid;
		lens[i] = d.length;
	}
	if(!changed || (new = ndbopen(files)) == nil)
		return;
	ndbclose(db);
	db = new;
}

/* a service's port on a network, or -1 */
static int
service(char *net, char *svc)
{
	Ndbtuple *t;
	char *p;
	int at;

	for(p = svc; *p >= '0' && *p <= '9'; p++)
		;
	if(*p == 0 && p != svc)
		return atoi(svc) <= 65535 ? atoi(svc) : -1;
	at = 0;
	while(db != nil && (t = ndbsearch(db, &at, net, svc)) != nil)
		if((p = ndbget(t, "port")) != nil)
			return atoi(p);
	return -1;
}

/* a machine's addresses as the database has them */
static int
local(char *name, u32 *addr, int max)
{
	Ndbtuple *t, *u;
	int at, n, i;
	static char *attrs[] = {"sys", "dom"};

	n = 0;
	for(i = 0; i < (int)nelem(attrs); i++){
		at = 0;
		while(db != nil && (t = ndbsearch(db, &at, attrs[i], name)) != nil)
			for(u = t; u != nil; u = u->next)
				if(n < max && strcmp(u->attr, "ip") == 0 && parseaddr(u->val, &addr[n]) == 0)
					n++;
	}
	return n;
}

/* and as dns does: how many, or -1 with the error string saying why */
static int
bydns(char *name, u32 *addr, int max)
{
	char buf[256], *f[3];
	int fd, n, k;

	if((fd = open("/net/dns", ORDWR)) < 0){
		werrstr("unknown machine: %s", name);
		return -1;
	}
	n = snprint(buf, sizeof buf, "%s ip", name);
	if(write(fd, buf, n) != n){
		close(fd);
		return -1;
	}
	seek(fd, 0, 0);
	n = 0;
	while(n < max && (k = read(fd, buf, sizeof buf - 1)) > 0){
		buf[k] = 0;
		if(getfields(buf, f, 3, 1, " \n") == 3 && parseaddr(f[2], &addr[n]) == 0)
			n++;
	}
	close(fd);
	return n;
}

/* s's answers into q: nil, or an error (in err) */
static char*
answer(Srv *s, char *str, Query *q, char *err)
{
	static char *nets[] = {"tcp"};
	char buf[Maxquery], hbuf[sizeof ((Ndbtuple*)0)->val], a[Ipaddrlen], *net, *host, *svc, *p, *v;
	u32 addr[Maxans];
	int n, i, j, k, port, at, any;
	char *net1[1], **try;
	Ndbtuple *t;

	strecpy(buf, buf + sizeof buf, str);
	if((p = strchr(buf, '\n')) != nil)
		*p = 0;
	net = "net";
	host = buf;
	if((p = strchr(buf, '!')) != nil){
		*p = 0;
		net = buf;
		host = p+1;
	}
	svc = nil;
	if((p = strchr(host, '!')) != nil){
		*p = 0;
		svc = p+1;
	}
	net1[0] = net;
	try = strcmp(net, "net") == 0 ? nets : net1;
	k = strcmp(net, "net") == 0 ? nelem(nets) : 1;
	if(strcmp(try[0], "tcp") != 0 && strcmp(try[0], "udp") != 0 && strcmp(try[0], "icmp") != 0){
		snprint(err, ERRMAX, "unknown network: %s", net);
		return err;
	}
	any = strcmp(host, "*") == 0;
	n = 0;
	srvlock(s);
	refresh();
	if(host[0] == '$'){
		at = 0;
		v = nil;
		if(db != nil && (t = ndbsearch(db, &at, host+1, nil)) != nil)
			v = ndbget(t, host+1);
		if(v == nil){
			srvunlock(s);
			snprint(err, ERRMAX, "no %s is known", host+1);
			return err;
		}
		strecpy(hbuf, hbuf + sizeof hbuf, v);
		host = hbuf;
	}
	if(!any){
		if(parseaddr(host, &addr[0]) == 0)
			n = 1;
		else
			n = local(host, addr, Maxans);
	}
	srvunlock(s);
	if(!any && n == 0){
		if(host[0] == 0)
			return "no machine named";
		n = bydns(host, addr, Maxans);
		if(n <= 0){
			if(n < 0)
				snprint(err, ERRMAX, "%r");
			else
				snprint(err, ERRMAX, "%s has no address", host);
			return err;
		}
	}
	q->n = 0;
	q->next = 0;
	for(i = 0; i < k; i++){
		srvlock(s);
		port = svc == nil ? -2 : strcmp(svc, "*") == 0 ? 0 : service(try[i], svc);
		srvunlock(s);
		if(port == -2){
			if(strcmp(try[i], "icmp") != 0)
				return "no service named";
			port = 0;
		}
		if(port < 0){
			snprint(err, ERRMAX, "unknown service: %s", svc);
			return err;
		}
		if(any)
			snprint(q->ans[q->n++], Anslen, "%s/%s/clone *!%d", netdir, try[i], port);
		for(j = 0; j < n && q->n < Maxans; j++)
			snprint(q->ans[q->n++], Anslen, "%s/%s/clone %s!%d", netdir, try[i], ipfmt(addr[j], a), port);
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
	else if(strcmp(name, "cs") == 0)
		*qid = (Qid){Qcs, 0, QTFILE};
	else
		return "file does not exist";
	return nil;
}

static void
putquery(Query *q)
{
	if(q != nil && --q->ref == 0)
		free(q);
}

static void
fsdestroyfid(Fid *fid)
{
	putquery(fid->aux);
}

static void
fsopen(Req *r)
{
	if(r->fid->qid.path == Qcs)
		r->fid->aux = nil;
	respond(r, nil);
}

static void
fillstat(Dir *d, int q)
{
	memset(d, 0, sizeof *d);
	d->qid = (Qid){q, 0, q == Qroot ? QTDIR : QTFILE};
	d->mode = q == Qroot ? DMDIR|0555 : 0666;
	d->atime = d->mtime = time(nil);
	d->name = q == Qroot ? "/" : "cs";
	d->uid = d->gid = d->muid = "torch";
}

static int
dirgen(int n, Dir *d, void *aux)
{
	USED(aux);
	if(n > 0)
		return -1;
	fillstat(d, Qcs);
	return 0;
}

static void
fsread(Req *r)
{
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
	if(q == nil || q->next >= q->n){
		r->ofcall.count = 0;
		respond(r, nil);
		return;
	}
	n = strlen(q->ans[q->next]);
	if(n > (long)r->ifcall.count)
		n = r->ifcall.count;
	memmove(r->ofcall.data, q->ans[q->next++], n);
	r->ofcall.count = n;
	respond(r, nil);
}

static char*
dowrite(Req *r, char *err)
{
	char str[Maxquery], *e;
	Query *q;
	Srv *s;

	s = r->srv;
	memmove(str, r->ifcall.data, r->ifcall.count);
	str[r->ifcall.count] = 0;
	q = mallocz(sizeof *q, 1);
	if(q == nil)
		return "out of memory";
	q->ref = 1;
	e = answer(s, str, q, err);
	srvlock(s);
	if(e != nil)
		putquery(q);
	else{
		putquery(r->fid->aux);
		r->fid->aux = q;
		r->ofcall.count = r->ifcall.count;
	}
	srvunlock(s);
	return e;
}

static void
fswrite(Req *r)
{
	if(r->fid->qid.path != Qcs){
		respond(r, "permission denied");
		return;
	}
	if(r->ifcall.count >= Maxquery){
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
	.open = fsopen,
	.read = fsread,
	.write = fswrite,
	.stat = fsstat,
	.destroyfid = fsdestroyfid,
};

void
main(int argc, char **argv)
{
	char *name, *mtpt;

	argv0 = "cs";
	name = "cs";
	mtpt = "/net";
	ARGBEGIN{
	case 's':
		name = EARGF(usage());
		mtpt = nil;
		break;
	case 'm':
		mtpt = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	if(argc != 0)
		usage();
	postmountsrv(&fs, name, mtpt, MAFTER);
	exits(nil);
}
