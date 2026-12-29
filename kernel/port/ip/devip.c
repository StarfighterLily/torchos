#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "net.h"
#include "ip.h"

/*
 * #I, the Internet protocols as files (docs/network.md; ip(3)): a
 * directory for each protocol, holding its conversations, each a directory
 * of its own, made by opening clone; Plan 9's, but that a ctl opened by
 * its name reads as the commands that would make the conversation what it
 * is (one opened through clone or listen reads as its number), and that a
 * conversation nobody has open goes when its protocol has done with it.
 */

enum {
	Qtop,
	Qarp,
	Qiproute,
	Qipselftab,
	Qndb,
	Qproto,
	Qclone,
	Qstats,
	Qconv,
	Qctl,
	Qdata,
	Qlisten,
	Qlocal,
	Qremote,
	Qstatus,

	Rxmax	= 128,		/* packets waiting to be read, */
	Ndbmax	= 4096,
	Textmax	= 16*1024,	/* a file made up as it's read */
	Portmin	= 49152,	/* those given out */
	Portmax	= 65535,
	Ngiven	= 512,
};

#define QID(p, x, t)	((u64)(p)<<24 | (u64)(x)<<8 | (t))
#define TYPE(path)	((int)((path) & 0xff))
#define CONV(path)	((int)((path)>>8 & 0xffff))
#define PROTO(path)	(protos[(path)>>24])

QLock iplock;

Proto *protos[] = {
	&ipifcproto,
	&icmpproto,
	&tcpproto,
	&udpproto,
	nil,
};

static struct {
	char	text[Ndbmax];
	int	n;
	u32	vers;
} ndb;

static char genname[KNAMELEN];	/* what ipgen gives devdir (nothing waits between: the big lock, and dirout) */

static Dirtab topdir[] = {
	{"arp",		{Qarp, 0, QTFILE},	0,	0664},
	{"iproute",	{Qiproute, 0, QTFILE},	0,	0664},
	{"ipselftab",	{Qipselftab, 0, QTFILE}, 0,	0444},
	{"ndb",		{Qndb, 0, QTFILE},	0,	0664},
};

static Dirtab protodir[] = {
	{"clone",	{Qclone, 0, QTFILE},	0,	0660},
	{"stats",	{Qstats, 0, QTFILE},	0,	0444},
};

static Dirtab convdir[] = {
	{"ctl",		{Qctl, 0, QTFILE},	0,	0660},
	{"data",	{Qdata, 0, QTFILE},	0,	0660},
	{"listen",	{Qlisten, 0, QTFILE},	0,	0660},
	{"local",	{Qlocal, 0, QTFILE},	0,	0444},
	{"remote",	{Qremote, 0, QTFILE},	0,	0444},
	{"status",	{Qstatus, 0, QTFILE},	0,	0444},
};

/* iplock held: a conversation nobody has; error if there can't be another */
Conv*
newconv(Proto *p)
{
	Conv *c;
	int i;

	for(i = 0; i < Maxconv && p->conv[i] != nil; i++)
		;
	if(i == Maxconv){
		if(p->reclaim == nil || !p->reclaim())
			errorf("%s: %d conversations already", p->name, Maxconv);
		for(i = 0; i < Maxconv-1 && p->conv[i] != nil; i++)
			;
	}
	c = malloc(sizeof *c);
	if(c == nil)
		error(Enomem);
	c->p = p;
	c->x = i;
	c->ttl = Ttl;
	c->rx.q.max = Rxmax;
	if(p->create != nil && p->create(c) < 0){
		free(c);
		error(Enomem);
	}
	p->conv[i] = c;
	if(i >= p->nconv)
		p->nconv = i+1;
	return c;
}

/* iplock held: c goes, if it can */
void
convfree(Conv *c)
{
	Proto *p;

	p = c->p;
	if(c->inuse > 0 || (p->done != nil && !p->done(c)))
		return;
	p->conv[c->x] = nil;
	bqflush(&c->rx.q);
	if(p->destroy != nil)
		p->destroy(c);
	free(c);
}

/* iplock held: one Chan fewer has it open. A call nobody's taken yet isn't ended by somebody's having looked at it. */
static void
release(Conv *c)
{
	if(--c->inuse > 0)
		return;
	if(c->listener != nil){
		convfree(c);
		return;
	}
	if(c->p->close != nil)
		c->p->close(c);
	convfree(c);
}

/*
 * A conversation's queue of packets may take Rxbytes, committed from when
 * it's made until it goes.
 */
int
rxcreate(Conv *c)
{
	USED(c);
	return commit(Rxbytes >> PGSHIFT);
}

void
rxdestroy(Conv *c)
{
	USED(c);
	uncommit(Rxbytes >> PGSHIFT);
}

void
rxput(Conv *c, Block *b)
{
	usize n;

	n = blocksize(b);
	if(c->rx.bytes + n > Rxbytes){
		blockfree(b);
		return;
	}
	if(bqput(&c->rx.q, b) < 0)
		return;
	c->rx.bytes += n;
	wakeup(&c->rr);
}

static int
rxready(void *v)
{
	Conv *c;

	c = v;
	return c->rx.q.head != nil || c->err != nil;
}

long
rxread(Conv *c, void *buf, long n)
{
	Block *b;
	char *err;

	if(c->state == Cidle)
		error("not connected");
	qlock(&c->rq);
	if(waserror()){
		up->psstate = nil;
		qunlock(&c->rq);
		nexterror();
	}
	up->psstate = "Net";
	for(;;){
		qlock(&iplock);
		b = bqget(&c->rx.q);
		if(b != nil)
			c->rx.bytes -= blocksize(b);
		err = c->err;
		if(b == nil)
			c->err = nil;
		qunlock(&iplock);
		if(b != nil)
			break;
		if(err != nil)
			error(err);
		sleep(&c->rr, rxready, c);
	}
	up->psstate = nil;
	poperror();
	qunlock(&c->rq);
	if(waserror()){
		blockfree(b);
		nexterror();
	}
	if((usize)n > BLEN(b))
		n = BLEN(b);
	memmove(buf, b->rp, n);
	poperror();
	blockfree(b);
	return n;
}

/* is another announced there, or (laddr of any) at all? */
int
lportused(Proto *p, u32 laddr, u16 port)
{
	Conv *c;
	int i;

	for(i = 0; i < p->nconv; i++){
		c = p->conv[i];
		if(c != nil && c->state == Cannounced && c->lport == port &&
		   (c->laddr == laddr || c->laddr == 0 || laddr == 0))
			return 1;
	}
	return 0;
}

static u16 given[Ngiven];	/* the ports freeport gave out last; iplock */
static u32 ngiven;

static int
justgiven(int port)
{
	int i;

	for(i = 0; i < Ngiven; i++)
		if(given[i] == port)
			return 1;
	return 0;
}

/*
 * A port no conversation of p's is on: anywhere in the range, so that nobody
 * can tell which is next, but not one given out a moment ago. The other end
 * of that one's connection may be in TIME-WAIT, and a SYN whose number is
 * still in its window is answered with a reset: isn() is past a window of
 * 64 KB only after a quarter of a second.
 */
u16
freeport(Proto *p)
{
	int i, j, port;
	u16 r;

	randomread((uchar*)&r, sizeof r);
	for(i = 0; i <= Portmax - Portmin; i++){
		port = Portmin + (r + i) % (Portmax - Portmin + 1);
		for(j = 0; j < p->nconv; j++)
			if(p->conv[j] != nil && p->conv[j]->lport == port)
				break;
		if(j == p->nconv && !justgiven(port)){
			given[ngiven++ % Ngiven] = port;
			return port;
		}
	}
	return 0;
}

static void
mkqid(Qid *q, u64 path, int type)
{
	q->path = path;
	q->vers = 0;
	q->type = type;
}

static int
nprotos(void)
{
	return nelem(protos) - 1;
}

static int
tabgen(Chan *c, int p, int x, Dirtab *tab, int ntab, char *name, int i, Dir *dp)
{
	Qid q;

	if(name != nil)
		for(i = 0; i < ntab && strcmp(tab[i].name, name) != 0; i++)
			;
	if(i >= ntab)
		return -1;
	if(tab[i].qid.path == Qlisten && !protos[p]->listens)
		return 0;
	if(tab[i].qid.path == Qdata && protos[p]->read == nil)
		return 0;
	mkqid(&q, QID(p, x, tab[i].qid.path), QTFILE);
	if(tab[i].qid.path == Qndb)
		q.vers = ndb.vers;
	devdir(c, q, tab[i].name, 0, eve, tab[i].perm, dp);
	return 1;
}

/* p's directory */
static int
protogen(Chan *c, int p, Dir *dp)
{
	Qid q;

	mkqid(&q, QID(p, 0, Qproto), QTDIR);
	devdir(c, q, protos[p]->name, 0, eve, DMDIR|0555, dp);
	return 1;
}

static int
convgen(Chan *c, int p, int x, Dir *dp)
{
	Qid q;
	int there;

	if(x < 0 || x >= Maxconv)
		return -1;
	qlock(&iplock);
	there = x < protos[p]->nconv ? protos[p]->conv[x] != nil : -1;
	qunlock(&iplock);
	if(there <= 0)
		return there;
	mkqid(&q, QID(p, x, Qconv), QTDIR);
	snprint(genname, sizeof genname, "%d", x);
	devdir(c, q, genname, 0, eve, DMDIR|0555, dp);
	return 1;
}

/* name as a conversation's number, or -1 */
static int
number(char *s)
{
	int n;

	if(*s == 0 || (*s == '0' && s[1] != 0))
		return -1;
	for(n = 0; *s >= '0' && *s <= '9'; s++)
		if((n = n*10 + (*s - '0')) >= Maxconv)
			return -1;
	return *s == 0 ? n : -1;
}

static int
ipgen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	Qid q;
	int t, p, r;

	USED(tab);
	USED(ntab);
	t = TYPE(c->qid.path);
	p = c->qid.path >> 24;
	if(i == DEVDOTDOT){
		if(t == Qconv)
			return protogen(c, p, dp);
		mkqid(&q, Qtop, QTDIR);
		devdir(c, q, "#I", 0, eve, DMDIR|0555, dp);
		return 1;
	}
	if(t < Qproto){
		r = tabgen(c, 0, 0, topdir, nelem(topdir), name, i, dp);
		if(r >= 0)
			return r;
		i -= nelem(topdir);
		if(name != nil)
			for(i = 0; i < nprotos() && strcmp(protos[i]->name, name) != 0; i++)
				;
		return i < nprotos() ? protogen(c, i, dp) : -1;
	}
	if(t < Qconv){
		r = tabgen(c, p, 0, protodir, nelem(protodir), name, i, dp);
		if(r >= 0)
			return r;
		if(name != nil)
			return convgen(c, p, number(name), dp) == 1 ? 1 : -1;
		return convgen(c, p, i - nelem(protodir), dp);
	}
	r = tabgen(c, p, CONV(c->qid.path), convdir, nelem(convdir), name, i, dp);
	return r == 0 && name != nil ? -1 : r;
}

static Chan*
ipattach(char *spec)
{
	return devattach('I', spec);
}

static Chan*
ipwalk(Chan *c, char *name)
{
	return devwalk(c, name, nil, 0, ipgen);
}

static int
ipstat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, nil, 0, ipgen);
}

/* iplock held */
static Conv*
chanconv(Chan *c)
{
	Conv *cv;

	cv = PROTO(c->qid.path)->conv[CONV(c->qid.path)];
	if(cv == nil)
		error(Enonexist);
	return cv;
}

static int
ringing(void *v)
{
	return ((Conv*)v)->ring;
}

/* iplock held: the call that's waited longest to be taken, or nil */
static Conv*
firstcall(Conv *l)
{
	Conv *c, *first;
	int i;

	first = nil;
	for(i = 0; i < l->p->nconv; i++){
		c = l->p->conv[i];
		if(c != nil && c->listener == l && c->arrived && (first == nil || c->callno < first->callno))
			first = c;
	}
	return first;
}

/* wait for a call to l and take it: its conversation, open */
static Conv*
takecall(Chan *c)
{
	Conv *l, *nc;

	qlock(&iplock);
	if(waserror()){
		qunlock(&iplock);
		nexterror();
	}
	l = chanconv(c);
	if(l->state != Cannounced)
		error("not announced");
	l->inuse++;		/* kept while it's waited on */
	poperror();
	qunlock(&iplock);
	qlock(&l->lq);
	if(waserror()){
		up->psstate = nil;
		qunlock(&l->lq);
		qlock(&iplock);
		release(l);
		qunlock(&iplock);
		nexterror();
	}
	up->psstate = "Listen";
	for(;;){
		qlock(&iplock);
		nc = firstcall(l);
		if(nc != nil)
			break;
		l->ring = 0;
		qunlock(&iplock);
		sleep(&l->lr, ringing, l);
	}
	up->psstate = nil;
	nc->listener = nil;
	nc->arrived = 0;
	nc->inuse++;		/* somebody may have opened it by its name already */
	poperror();
	qunlock(&l->lq);
	release(l);
	qunlock(&iplock);
	return nc;
}

static Chan*
ipopen(Chan *c, int omode)
{
	Conv *cv;
	int t, p;

	c = devopen(c, omode, nil, 0, ipgen);
	t = TYPE(c->qid.path);
	p = c->qid.path >> 24;
	if(t == Qndb && (omode & OTRUNC)){
		qlock(&iplock);
		ndb.n = 0;
		ndb.vers++;
		qunlock(&iplock);
	}
	if(t != Qclone && t <= Qconv)
		return c;
	c->flag &= ~COPEN;	/* until there's nothing left to fail */
	if(t == Qlisten){
		cv = takecall(c);
		c->qid.path = QID(p, cv->x, Qctl);
		c->aux = cv;		/* its ctl reads as its number */
		c->flag |= COPEN;
		return c;
	}
	if(t == Qclone)
		ipkprocs();
	qlock(&iplock);
	if(waserror()){
		qunlock(&iplock);
		nexterror();
	}
	if(t == Qclone){
		cv = newconv(protos[p]);
		c->qid.path = QID(p, cv->x, Qctl);
		c->aux = cv;
	}else
		cv = chanconv(c);
	cv->inuse++;
	poperror();
	qunlock(&iplock);
	c->flag |= COPEN;
	return c;
}

static void
ipclose(Chan *c)
{
	if(!(c->flag & COPEN) || TYPE(c->qid.path) <= Qconv)
		return;
	qlock(&iplock);
	release(PROTO(c->qid.path)->conv[CONV(c->qid.path)]);
	qunlock(&iplock);
}

/* a conversation's ctl: the commands that make it what it is */
static void
ctltext(Conv *c, char *buf, int n)
{
	char a[Addrlen];
	int k;

	k = 0;
	buf[0] = 0;
	if(c->p != &ipifcproto){
		if(c->state == Cconnected)
			k = snprint(buf, n, "connect %s!%d %d\n", ipstr(c->raddr, a), c->rport, c->lport);
		else if(c->state == Cannounced)
			k = snprint(buf, n, "announce %s!%d\n", c->laddr != 0 ? ipstr(c->laddr, a) : "*", c->lport);
		k += snprint(buf+k, n-k, "ttl %d\n", c->ttl);
	}
	if(c->p->ctlstate != nil)
		c->p->ctlstate(c, buf+k, n-k);
}

/* the text of a file that's made up as it's read, in buf; iplock held */
static void
filetext(Chan *c, char *buf, int n)
{
	char a[Addrlen];
	Conv *cv;
	Proto *p;
	int t;

	t = TYPE(c->qid.path);
	p = PROTO(c->qid.path);
	buf[0] = 0;
	switch(t){
	case Qarp:
		arpread(buf, n);
		return;
	case Qiproute:
		routeread(buf, n);
		return;
	case Qipselftab:
		selfread(buf, n);
		return;
	case Qstats:
		if(p->stats != nil)
			p->stats(buf, n);
		return;
	}
	cv = chanconv(c);
	switch(t){
	case Qctl:
		if(c->aux != nil)
			snprint(buf, n, "%d", cv->x);
		else
			ctltext(cv, buf, n);
		return;
	case Qlocal:
		snprint(buf, n, "%s!%d\n", ipstr(cv->laddr, a), cv->lport);
		return;
	case Qremote:
		snprint(buf, n, "%s!%d\n", ipstr(cv->raddr, a), cv->rport);
		return;
	case Qstatus:
		p->status(cv, buf, n);
		return;
	}
}

static long
ndbread(void *buf, long n, vlong off)
{
	char *k;

	if((k = malloc(Ndbmax)) == nil)
		error(Enomem);
	if(waserror()){
		free(k);
		nexterror();
	}
	qlock(&iplock);
	if(off >= ndb.n)
		n = 0;
	else if(n > ndb.n - off)
		n = ndb.n - off;
	if(n > 0)
		memmove(k, ndb.text + off, n);
	qunlock(&iplock);
	memmove(buf, k, n);
	poperror();
	free(k);
	return n;
}

static long
ndbwrite(void *buf, long n, vlong off)
{
	char *k;

	if(off < 0 || off > Ndbmax || n > Ndbmax - off)
		error(Efbig);
	if((k = malloc(Ndbmax)) == nil)
		error(Enomem);
	if(waserror()){
		free(k);
		nexterror();
	}
	memmove(k, buf, n);
	qlock(&iplock);
	if(off > ndb.n)
		memset(ndb.text + ndb.n, ' ', off - ndb.n);
	memmove(ndb.text + off, k, n);
	if(off + n > ndb.n)
		ndb.n = off + n;
	ndb.vers++;
	qunlock(&iplock);
	poperror();
	free(k);
	return n;
}

static long
ipread(Chan *c, void *buf, long n, vlong off)
{
	char *tmp;
	Conv *cv;
	Proto *p;
	int t;

	if(c->qid.type & QTDIR)
		return devdirread(c, buf, n, nil, 0, ipgen);
	t = TYPE(c->qid.path);
	p = PROTO(c->qid.path);
	if(t == Qndb)
		return ndbread(buf, n, off);
	if(t == Qdata){
		cv = p->conv[CONV(c->qid.path)];	/* this Chan being open, it stays */
		return p->read(cv, buf, n);
	}
	if((tmp = malloc(Textmax)) == nil)
		error(Enomem);
	if(waserror()){
		free(tmp);
		nexterror();
	}
	qlock(&iplock);
	if(waserror()){
		qunlock(&iplock);
		nexterror();
	}
	filetext(c, tmp, Textmax);
	poperror();
	qunlock(&iplock);
	if(t == Qctl && c->aux == nil)
		n = ctlread(c, buf, n, off, tmp, p->help);
	else if(t == Qiproute)
		n = ctlread(c, buf, n, off, tmp, "add network mask gateway\nremove network mask [gateway]\nflush\n");
	else if(t == Qarp)
		n = ctlread(c, buf, n, off, tmp, "add address ether\ndel address\nflush\n");
	else
		n = readstr(off, buf, n, tmp);
	poperror();
	free(tmp);
	return n;
}

/* "address!port", "*!port" or "port": the port; *addr is 0 for any */
static int
parseport(char *s, u32 *addr)
{
	char *e;
	int port;

	*addr = 0;
	if(s[0] == '*' && s[1] == '!')
		s += 2;
	else if((e = parseip(s, addr)) != nil && *e == '!')
		s = e+1;
	else
		*addr = 0;
	if(strcmp(s, "*") == 0)
		return 0;
	port = parsenum(s, 0, 65535);
	return port;
}

/* iplock held */
static void
ctlconnect(Conv *c, int nf, char **f)
{
	u32 raddr;
	int rport, lport;

	rport = parseport(f[1], &raddr);
	lport = nf > 2 ? parsenum(f[2], 1, 65535) : 0;
	if(c->state == Cconnected && c->raddr == raddr && c->rport == rport && (lport == 0 || lport == c->lport))
		return;			/* it is: a ctl written back as it read */
	if(c->state != Cidle)
		error("connected or announced already");
	if(raddr == 0 || IPMULTI(raddr) || (c->p != &udpproto && (raddr == Ipbcast || ipselfbcast(raddr))))
		errorf("no machine has that address: %s", f[1]);
	if(rport == 0 && c->p != &icmpproto)
		error("no port");
	c->laddr = ipsrc(raddr);
	if(c->laddr == 0)
		error("no route");
	if(lport == 0 && (lport = freeport(c->p)) == 0)
		error("no port is free");
	c->lport = lport;
	c->raddr = raddr;
	c->rport = rport;
	c->err = nil;
	for(int i = 0; i < c->p->nconv; i++){
		Conv *o = c->p->conv[i];
		if(o != nil && o != c && o->state == Cconnected && o->lport == lport && o->laddr == c->laddr &&
		   o->raddr == raddr && o->rport == rport){
			c->lport = 0;
			error(Einuse);
		}
	}
	c->state = Cconnected;
	if(c->p->connect != nil)
		c->p->connect(c);
}

static void
ctlannounce(Conv *c, char **f)
{
	u32 laddr;
	int port;

	if(c->p->announce == nil)
		error("it can't be announced");
	port = parseport(f[1], &laddr);
	if(c->state == Cannounced && c->laddr == laddr && c->lport == port)
		return;
	if(c->state != Cidle)
		error("connected or announced already");
	if(laddr != 0 && !ipself(laddr))
		errorf("not an address of this machine: %s", f[1]);
	if(port == 0 && (port = freeport(c->p)) == 0)
		error("no port is free");
	if(lportused(c->p, laddr, port))
		error("the port is in use");
	c->laddr = laddr;
	c->lport = port;
	c->state = Cannounced;
	c->p->announce(c);
}

static int
connectdone(void *v)
{
	Conv *c;

	c = v;
	return !c->p->connecting(c);
}

/* until it has an answer, or won't have */
static void
waitconnect(Conv *c)
{
	char *err;

	if(c->p->connecting == nil)
		return;
	qlock(&c->cq);		/* one process at a time sleeps on cr: hangup doesn't wait for it */
	if(waserror()){
		qunlock(&c->cq);
		nexterror();
	}
	up->psstate = "Connect";
	if(waserror()){
		up->psstate = nil;
		nexterror();
	}
	while(!connectdone(c))
		sleep(&c->cr, connectdone, c);
	poperror();
	up->psstate = nil;
	poperror();
	qunlock(&c->cq);
	qlock(&iplock);
	err = c->err;
	qunlock(&iplock);
	if(err != nil)
		error(err);
}

/* the Ethernet whose directory path is; the big lock is wanted */
static Ether*
etherpath(char *path)
{
	Ether *e;
	Chan *c;

	if(!up->big)
		biglock();
	c = namec(path, Aaccess, 0, 0);
	e = etherchan(c);
	cclose(c);
	if(e == nil)
		errorf("not an Ethernet: %s", path);
	return e;
}

static void
convctl(void *v, int nf, char **f, char *line)
{
	Ether *e;
	Conv *c;
	int conn;

	c = v;
	e = nil;
	conn = 0;
	if(c->p == &ipifcproto && nf == 3 && strcmp(f[0], "bind") == 0 && strcmp(f[1], "ether") == 0)
		e = etherpath(f[2]);
	qlock(&iplock);
	if(waserror()){
		qunlock(&iplock);
		nexterror();
	}
	if(c->p == &ipifcproto && strcmp(f[0], "bind") == 0){
		if(e != nil || (nf == 2 && strcmp(f[1], "loopback") == 0))
			ifcbind(c, f[1], e != nil ? f[2] : nil, e);
		else
			errorf("unknown control message: %s", line);
	}else if(c->p != &ipifcproto && (nf == 2 || nf == 3) && strcmp(f[0], "connect") == 0){
		ctlconnect(c, nf, f);
		conn = 1;
	}else if(c->p != &ipifcproto && nf == 2 && strcmp(f[0], "announce") == 0)
		ctlannounce(c, f);
	else if(c->p != &ipifcproto && nf == 2 && strcmp(f[0], "ttl") == 0)
		c->ttl = parsenum(f[1], 1, 255);
	else if(c->p->ctl == nil || c->p->ctl(c, nf, f) < 0)
		errorf("unknown control message: %s", line);
	poperror();
	qunlock(&iplock);
	if(conn)
		waitconnect(c);
}

static void
topctl(void *v, int nf, char **f, char *line)
{
	qlock(&iplock);
	if(waserror()){
		qunlock(&iplock);
		nexterror();
	}
	if(TYPE(((Chan*)v)->qid.path) == Qarp)
		arpctl(nf, f, line);
	else
		routectl(nf, f, line);
	poperror();
	qunlock(&iplock);
}

static long
ipwrite(Chan *c, void *buf, long n, vlong off)
{
	Conv *cv;
	Proto *p;

	if(c->qid.type & QTDIR)
		error(Eisdir);
	p = PROTO(c->qid.path);
	cv = p->conv[CONV(c->qid.path)];	/* a conversation's, if it's one's: this Chan being open, it stays */
	switch(TYPE(c->qid.path)){
	case Qarp:
	case Qiproute:
		ctlwrite(c, buf, n, topctl, c);
		return n;
	case Qndb:
		return ndbwrite(buf, n, off);
	case Qctl:
		ctlwrite(c, buf, n, convctl, cv);
		return n;
	case Qdata:
		if(p->write == nil)
			error(Eperm);
		return p->write(cv, buf, n);
	}
	error(Eperm);
}

static void
ipinit(void)
{
	qlock(&iplock);
	ipifcinit();
	qunlock(&iplock);
	netloginit();
}

Dev ipdevtab = {
	.dc = 'I',
	.name = "ip",
	.nobig = 1,
	.init = ipinit,
	.attach = ipattach,
	.walk = ipwalk,
	.stat = ipstat,
	.open = ipopen,
	.create = devcreate,
	.close = ipclose,
	.read = ipread,
	.write = ipwrite,
	.remove = devremove,
	.wstat = devwstat,
};
