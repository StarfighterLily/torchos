#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "net.h"

/*
 * #l, the Ethernet interfaces (docs/network.md, "Interfaces"; ether(3)): a
 * directory for each card, ether0, ether1..., with its address and counts,
 * a ctl, and conversations, which are opened through clone as Plan 9's
 * are. A conversation is given every frame of the type it connects to
 * (-1 for all of them, those sent too), a frame to each read of its data,
 * and sends a frame with each write. The kernel's own users (#I) are given
 * theirs in place (etherkuse).
 *
 * Frames come from a driver's kernel process and go through its transmit;
 * nothing here needs the big lock but walking and opening. The interface's
 * ctl makes it a bad network, for tests: frames dropped, sent twice, or
 * overtaken by the next.
 */

enum {
	Qtop,
	Qether,
	Qaddr,
	Qclone,
	Qectl,
	Qifstats,
	Qstats,
	Qconv,
	Qctl,
	Qdata,
	Qtype,

	Tnone	= -2,		/* a conversation that hasn't connected */
	Tall	= -1,
	Inmax	= 128,		/* frames waiting to be read */
	Incommit = Inmax*2*KB >> PGSHIFT,	/* what those may take, in pages */
	Outmax	= 256,		/* frames waiting for the card */
	Chance	= 10000,	/* what a fault's chance is out of */
};

#define QID(e, f, t)	((u64)(e)<<16 | (u64)(f)<<8 | (t))
#define TYPE(path)	((int)((path) & 0xff))
#define FILE(path)	((int)((path)>>8 & 0xff))
#define ETHER(path)	(ethers[(path)>>16])

typedef struct Netherf Netherf;
struct Netherf {
	int	x;		/* its number */
	int	inuse;		/* Chans open on it (e->lk) */
	int	type;
	int	prom;		/* it wants frames meant for others too */
	Lock	l;
	Bqueue	iq;
	Rendez	r;
	QLock	rlk;		/* one reader at a time */
};

static Ether *ethers[Nether];
static int nether;		/* they're added at boot, before any process reads this */
static char convname[KNAMELEN];	/* what ethergen gives devdir, which keeps the pointer (nothing waits between: the big lock, and dirout) */

int
etheradd(Ether *e)
{
	if(nether >= Nether){
		print("torch: ether: no room for a %s\n", e->model);
		return -1;
	}
	e->n = nether;
	snprint(e->name, sizeof e->name, "ether%d", nether);
	e->oq.max = Outmax;
	ethers[nether++] = e;
	print("torch: %s: %s, %02x%02x%02x%02x%02x%02x\n", e->name, e->model,
		e->ea[0], e->ea[1], e->ea[2], e->ea[3], e->ea[4], e->ea[5]);
	return 0;
}

/* the interface whose directory c is, or nil */
Ether*
etherchan(Chan *c)
{
	if(c->type != devno('l') || TYPE(c->qid.path) != Qether)
		return nil;
	return ETHER(c->qid.path);
}

int
etherkuse(Ether *e, int type, void (*f)(void*, Block*), void *arg)
{
	int i, at;

	at = -1;
	ilock(&e->fl);
	for(i = 0; i < Npayload; i++){
		if(e->kuser[i].f != nil && e->kuser[i].type == type)
			break;
		if(e->kuser[i].f == nil && at < 0)
			at = i;
	}
	if(i < Npayload)
		at = i;
	if(at >= 0){
		e->kuser[at].type = type;
		e->kuser[at].arg = arg;
		e->kuser[at].f = f;
	}
	iunlock(&e->fl);
	return at >= 0 ? 0 : -1;
}

/* a chance of n in Chance */
static int
chance(int n)
{
	static u64 seed = 88172645463325252ULL;
	u64 x;

	if(n == 0)
		return 0;
	/* Marsaglia's xorshift64; two CPUs at once only make it less regular */
	x = seed;
	x ^= x << 13;
	x ^= x >> 7;
	x ^= x << 17;
	seed = x;
	return (int)(x % Chance) < n;
}

/*
 * A frame on its way in or out, through the faults ctl has asked for, to
 * next. One chosen to be overtaken is kept until another has gone by.
 */
static void
faulty(Ether *e, int out, Block *b, void (*next)(Ether*, Block*))
{
	Block *nb, *held;

	if(e->fault.drop == 0 && e->fault.reorder == 0 && e->fault.dup == 0 && e->fault.held[out] == nil){
		next(e, b);
		return;
	}
	if(chance(e->fault.drop)){
		blockfree(b);
		return;
	}
	nb = chance(e->fault.dup) ? blockcopy(b) : nil;
	held = nil;
	ilock(&e->fl);
	if(e->fault.held[out] != nil){
		held = e->fault.held[out];
		e->fault.held[out] = nil;
	}else if(chance(e->fault.reorder)){
		e->fault.held[out] = b;
		b = nil;
	}
	iunlock(&e->fl);
	if(b != nil)
		next(e, b);
	if(nb != nil)
		next(e, nb);
	if(held != nil)
		next(e, held);
}

/* a copy of b for each conversation that wants it; sent: it's one of ours going out, which only a Tall is shown */
static void
tofiles(Ether *e, Block *b, int type, int forme, int sent)
{
	Netherf *f;
	Block *nb;
	int i, r;

	ilock(&e->fl);
	for(i = 0; i < Netherfile; i++){
		f = e->file[i];
		if(f == nil || (f->type != Tall && (sent || f->type != type)) || (!forme && !f->prom))
			continue;
		if((nb = blockcopy(b)) == nil)
			continue;
		ilock(&f->l);
		r = bqput(&f->iq, nb);
		iunlock(&f->l);
		if(r < 0)
			__atomic_add_fetch(&e->overflows, 1, __ATOMIC_RELAXED);
		wakeup(&f->r);
	}
	iunlock(&e->fl);
}

static void
deliver(Ether *e, Block *b)
{
	void (*fn)(void*, Block*);
	void *arg;
	int type, forme, i;

	type = nhgets(b->rp + 12);
	forme = (b->rp[0] & 1) || memcmp(b->rp, e->ea, Eaddrlen) == 0;
	tofiles(e, b, type, forme, 0);
	fn = nil;
	arg = nil;
	if(forme){
		ilock(&e->fl);
		for(i = 0; i < Npayload; i++)
			if(e->kuser[i].f != nil && e->kuser[i].type == type){
				fn = e->kuser[i].f;
				arg = e->kuser[i].arg;
			}
		iunlock(&e->fl);
	}
	if(fn != nil)
		fn(arg, b);
	else
		blockfree(b);
}

void
etheriq(Ether *e, Block *b)
{
	__atomic_add_fetch(&e->inpkts, 1, __ATOMIC_RELAXED);
	__atomic_add_fetch(&e->inbytes, BLEN(b), __ATOMIC_RELAXED);
	if(BLEN(b) < Etherhdr){
		blockfree(b);
		return;
	}
	faulty(e, 0, b, deliver);
}

static void
output(Ether *e, Block *b)
{
	int r;

	__atomic_add_fetch(&e->outpkts, 1, __ATOMIC_RELAXED);
	__atomic_add_fetch(&e->outbytes, BLEN(b), __ATOMIC_RELAXED);
	ilock(&e->ol);
	r = bqput(&e->oq, b);
	iunlock(&e->ol);
	if(r < 0)
		__atomic_add_fetch(&e->overflows, 1, __ATOMIC_RELAXED);
	e->transmit(e);
}

void
etheroq(Ether *e, Block *b)
{
	Block *nb;
	usize n;

	n = BLEN(b);
	if(n < Ethermin){
		/* not every card does this itself */
		if((usize)(b->lim - b->wp) < Ethermin - n){
			nb = blockcopy(b);
			blockfree(b);
			if((b = nb) == nil)
				return;
		}
		memset(b->wp, 0, Ethermin - n);
		b->wp += Ethermin - n;
	}
	tofiles(e, b, nhgets(b->rp + 12), 1, 1);
	faulty(e, 1, b, output);
}

/*
 * Frames that come faster than they can be dealt with would have the
 * driver's process, which nothing preempts, keep its CPU: while there are
 * always more, it takes its turn with the programs that compute.
 */
void
etherturn(int more)
{
	if(more){
		up->pri = up->basepri = Primin;
		yield();
	}else if(up->basepri != Prikproc)
		up->pri = up->basepri = Prikproc;
}

Block*
etheroget(Ether *e)
{
	Block *b;

	ilock(&e->ol);
	b = bqget(&e->oq);
	iunlock(&e->ol);
	return b;
}

static void
mkqid(Qid *q, u64 path, int type)
{
	q->path = path;
	q->vers = 0;
	q->type = type;
}

static Dirtab etherdir[] = {
	{"addr",	{Qaddr, 0, QTFILE},	0,	0444},
	{"clone",	{Qclone, 0, QTFILE},	0,	0660},
	{"ctl",		{Qectl, 0, QTFILE},	0,	0660},
	{"ifstats",	{Qifstats, 0, QTFILE},	0,	0444},
	{"stats",	{Qstats, 0, QTFILE},	0,	0444},
};

static Dirtab convdir[] = {
	{"ctl",		{Qctl, 0, QTFILE},	0,	0660},
	{"data",	{Qdata, 0, QTFILE},	0,	0660},
	{"type",	{Qtype, 0, QTFILE},	0,	0444},
};

/* entry i of tab, or the one called name, in e's directory or its conversation f's */
static int
tabgen(Chan *c, Ether *e, int f, Dirtab *tab, int ntab, char *name, int i, Dir *dp)
{
	Qid q;

	if(name != nil)
		for(i = 0; i < ntab && strcmp(tab[i].name, name) != 0; i++)
			;
	if(i >= ntab)
		return -1;
	mkqid(&q, QID(e->n, f, tab[i].qid.path), QTFILE);
	devdir(c, q, tab[i].name, 0, eve, tab[i].perm, dp);
	return 1;
}

/* e's conversation numbered i, if it's in use: -1 past the last there could be */
static int
fgen(Chan *c, Ether *e, int i, Dir *dp)
{
	Qid q;

	if(i >= Netherfile)
		return -1;
	if(e->file[i] == nil)
		return 0;
	mkqid(&q, QID(e->n, i, Qconv), QTDIR);
	snprint(convname, sizeof convname, "%d", i);
	devdir(c, q, convname, 0, eve, DMDIR|0555, dp);
	return 1;
}

/* name as a number below max, written as it would be; -1 if it isn't one */
static int
number(char *name, int max)
{
	int n;

	if(*name == 0 || (*name == '0' && name[1] != 0))
		return -1;
	for(n = 0; *name >= '0' && *name <= '9'; name++)
		if((n = n*10 + (*name - '0')) >= max)
			return -1;
	return *name == 0 ? n : -1;
}

static int
ethergen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	Ether *e;
	Qid q;
	int r, t;

	USED(tab);
	USED(ntab);
	t = TYPE(c->qid.path);
	if(t == Qtop){
		if(i == DEVDOTDOT){
			mkqid(&q, Qtop, QTDIR);
			devdir(c, q, "#l", 0, eve, DMDIR|0555, dp);
			return 1;
		}
		if(name != nil)
			for(i = 0; i < nether && strcmp(ethers[i]->name, name) != 0; i++)
				;
		if(i >= nether)
			return -1;
		mkqid(&q, QID(i, 0, Qether), QTDIR);
		devdir(c, q, ethers[i]->name, 0, eve, DMDIR|0555, dp);
		return 1;
	}
	e = ETHER(c->qid.path);
	if(i == DEVDOTDOT){
		if(t == Qether){
			mkqid(&q, Qtop, QTDIR);
			devdir(c, q, "#l", 0, eve, DMDIR|0555, dp);
		}else{
			mkqid(&q, QID(e->n, 0, Qether), QTDIR);
			devdir(c, q, e->name, 0, eve, DMDIR|0555, dp);
		}
		return 1;
	}
	if(t < Qconv){
		if(name != nil && *name >= '0' && *name <= '9'){
			i = number(name, Netherfile);
			return i < 0 || fgen(c, e, i, dp) != 1 ? -1 : 1;
		}
		r = tabgen(c, e, 0, etherdir, nelem(etherdir), name, i, dp);
		return r == 1 || name != nil ? r : fgen(c, e, i - nelem(etherdir), dp);
	}
	return tabgen(c, e, FILE(c->qid.path), convdir, nelem(convdir), name, i, dp);
}

static void
etherinit(void)
{
	int i;

	for(i = 0; i < nether; i++)
		if(ethers[i]->start(ethers[i]) < 0)
			print("torch: %s: no memory for its process\n", ethers[i]->name);
}

static Chan*
etherattach(char *spec)
{
	return devattach('l', spec);
}

static Chan*
etherwalk(Chan *c, char *name)
{
	return devwalk(c, name, nil, 0, ethergen);
}

static int
etherstat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, nil, 0, ethergen);
}

/* e->lk held: a conversation of e's nobody has; error if there are none left */
static Netherf*
newfile(Ether *e)
{
	Netherf *f;
	int i;

	for(i = 0; i < Netherfile && e->file[i] != nil; i++)
		;
	if(i == Netherfile)
		errorf("%s: %d conversations already", e->name, Netherfile);
	if(commit(Incommit) < 0)
		error(Enomem);
	f = malloc(sizeof *f);
	if(f == nil){
		uncommit(Incommit);
		error(Enomem);
	}
	f->x = i;
	f->type = Tnone;
	f->iq.max = Inmax;
	ilock(&e->fl);
	e->file[i] = f;
	iunlock(&e->fl);
	return f;
}

static Chan*
etheropen(Chan *c, int omode)
{
	Netherf *f;
	Ether *e;
	int t;

	c = devopen(c, omode, nil, 0, ethergen);
	t = TYPE(c->qid.path);
	if(t != Qclone && t <= Qconv)
		return c;
	c->flag &= ~COPEN;	/* until there's nothing left to fail */
	e = ETHER(c->qid.path);
	qlock(&e->lk);
	if(waserror()){
		qunlock(&e->lk);
		nexterror();
	}
	if(t == Qclone){
		f = newfile(e);
		c->qid.path = QID(e->n, f->x, Qctl);
		c->aux = e;		/* its ctl reads as its number */
	}else if((f = e->file[FILE(c->qid.path)]) == nil)
		error(Enonexist);
	f->inuse++;
	poperror();
	qunlock(&e->lk);
	c->flag |= COPEN;
	return c;
}

/* e->lk held: f wants frames for others, or no longer does */
static void
setprom(Ether *e, Netherf *f, int on)
{
	if(f->prom == on)
		return;
	f->prom = on;
	e->nprom += on ? 1 : -1;
	if(e->promisc != nil && e->nprom == on)
		e->promisc(e, on);	/* the first, or the last */
}

static void
etherclose(Chan *c)
{
	Netherf *f;
	Ether *e;

	if(!(c->flag & COPEN) || TYPE(c->qid.path) <= Qconv)
		return;
	e = ETHER(c->qid.path);
	qlock(&e->lk);
	f = e->file[FILE(c->qid.path)];
	if(--f->inuse == 0){
		setprom(e, f, 0);
		ilock(&e->fl);
		e->file[f->x] = nil;
		iunlock(&e->fl);
		bqflush(&f->iq);
		free(f);
		uncommit(Incommit);
	}
	qunlock(&e->lk);
}

static int
havein(void *a)
{
	return ((Netherf*)a)->iq.head != nil;
}

/* the next frame, as much of it as fits */
static long
dataread(Netherf *f, void *buf, long n)
{
	Block *b;

	qlock(&f->rlk);
	if(waserror()){
		up->psstate = nil;
		qunlock(&f->rlk);
		nexterror();
	}
	up->psstate = "Ether";
	for(;;){
		ilock(&f->l);
		b = bqget(&f->iq);
		iunlock(&f->l);
		if(b != nil)
			break;
		sleep(&f->r, havein, f);
	}
	up->psstate = nil;
	poperror();
	qunlock(&f->rlk);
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

static long
datawrite(Ether *e, void *buf, long n)
{
	Block *b;

	if(n < Etherhdr || n > Ethermax)
		errorf("an Ethernet frame is %d to %d bytes", Etherhdr, Ethermax);
	if((b = blockalloc(n)) == nil)
		error(Enomem);
	if(waserror()){
		blockfree(b);
		nexterror();
	}
	memmove(b->rp, buf, n);
	poperror();
	b->wp += n;
	memmove(b->rp + Eaddrlen, e->ea, Eaddrlen);
	etheroq(e, b);
	return n;
}

/* a chance of n in Chance, as a percentage */
static int
pct(char *buf, int n, char *verb, int v)
{
	if(v % 100 == 0)
		return snprint(buf, n, "%s %d%%\n", verb, v / 100);
	return snprint(buf, n, "%s %d.%02d%%\n", verb, v / 100, v % 100);
}

static long
etherread(Chan *c, void *buf, long n, vlong off)
{
	char tmp[512];
	Netherf *f;
	Ether *e;
	int k;

	if(c->qid.type & QTDIR)
		return devdirread(c, buf, n, nil, 0, ethergen);
	e = ETHER(c->qid.path);
	f = e->file[FILE(c->qid.path)];		/* a conversation's, kept by this Chan being open */
	switch(TYPE(c->qid.path)){
	case Qaddr:
		snprint(tmp, sizeof tmp, "%02x%02x%02x%02x%02x%02x", e->ea[0], e->ea[1], e->ea[2], e->ea[3], e->ea[4], e->ea[5]);
		return readstr(off, buf, n, tmp);
	case Qectl:
		k = snprint(tmp, sizeof tmp, "# %s\n# link %s", e->model, e->link ? "up" : "down");
		if(e->link && e->mbps != 0)
			k += snprint(tmp+k, sizeof tmp - k, " %d", e->mbps);
		k += snprint(tmp+k, sizeof tmp - k, "\n");
		k += pct(tmp+k, sizeof tmp - k, "drop", e->fault.drop);
		k += pct(tmp+k, sizeof tmp - k, "reorder", e->fault.reorder);
		pct(tmp+k, sizeof tmp - k, "dup", e->fault.dup);
		return ctlread(c, buf, n, off, tmp, "drop N%\nreorder N%\ndup N%\n");
	case Qifstats:
		k = e->ifstat != nil ? e->ifstat(e, tmp, sizeof tmp) : 0;
		tmp[k] = 0;
		return readstr(off, buf, n, tmp);
	case Qstats:
		snprint(tmp, sizeof tmp, "in %llu %llu\nout %llu %llu\noverflows %llu\nerrors %llu\n",
			e->inpkts, e->inbytes, e->outpkts, e->outbytes, e->overflows, e->errs);
		return readstr(off, buf, n, tmp);
	case Qctl:
		if(c->aux != nil){
			snprint(tmp, sizeof tmp, "%d", f->x);
			return readstr(off, buf, n, tmp);
		}
		k = 0;
		tmp[0] = 0;
		if(f->type != Tnone)
			k = snprint(tmp, sizeof tmp, "connect %d\n", f->type);
		if(f->prom)
			snprint(tmp+k, sizeof tmp - k, "promiscuous\n");
		return ctlread(c, buf, n, off, tmp, "connect type\npromiscuous\n");
	case Qdata:
		return dataread(f, buf, n);
	case Qtype:
		return readnum(off, buf, n, f->type, 12);
	}
	error(Egreg);
}

/* a word of ctl's as a number from min to max, decimal or 0x hexadecimal; error if it isn't */
static int
ctlnum(char *s, int min, int max)
{
	vlong v;
	int neg, d, base;
	char *p;

	p = s;
	neg = *p == '-';
	if(neg)
		p++;
	base = 10;
	if(p[0] == '0' && p[1] == 'x'){
		base = 16;
		p += 2;
	}
	if(*p == 0)
		errorf("bad number: %s", s);
	for(v = 0; *p != 0; p++){
		d = *p >= '0' && *p <= '9' ? *p - '0' : base == 16 && *p >= 'a' && *p <= 'f' ? *p - 'a' + 10 : 99;
		if(d >= base || (v = v*base + d) > 0x7fffffff)
			errorf("bad number: %s", s);
	}
	if(neg)
		v = -v;
	if(v < min || v > max)
		errorf("out of range: %s", s);
	return v;
}

static void
convctl(void *arg, int nf, char **f, char *line)
{
	Netherf *nf2;
	Chan *c;
	Ether *e;

	c = arg;
	e = ETHER(c->qid.path);
	nf2 = e->file[FILE(c->qid.path)];
	if(nf == 2 && strcmp(f[0], "connect") == 0)
		nf2->type = ctlnum(f[1], Tall, 0xffff);
	else if(nf == 1 && strcmp(f[0], "promiscuous") == 0)
		setprom(e, nf2, 1);
	else
		errorf("unknown control message: %s", line);
}

/* N% or N.NN%, as a chance in Chance */
static int
percent(char *s)
{
	char *p;
	int v, places;

	v = 0;
	places = -1;		/* digits after the point */
	for(p = s; *p != 0 && *p != '%'; p++){
		if(*p == '.' && places < 0){
			places = 0;
			continue;
		}
		if(*p < '0' || *p > '9' || places == 2 || v > Chance)
			errorf("bad percentage: %s", s);
		v = v*10 + (*p - '0');
		if(places >= 0)
			places++;
	}
	for(places = places < 0 ? 0 : places; places < 2; places++)
		v *= 10;
	if(p == s || (*p == '%' && p[1] != 0) || v > Chance)
		errorf("bad percentage: %s", s);
	return v;
}

static void
etherctl(void *arg, int nf, char **f, char *line)
{
	Ether *e;

	e = arg;
	if(nf == 2 && strcmp(f[0], "drop") == 0)
		e->fault.drop = percent(f[1]);
	else if(nf == 2 && strcmp(f[0], "reorder") == 0)
		e->fault.reorder = percent(f[1]);
	else if(nf == 2 && strcmp(f[0], "dup") == 0)
		e->fault.dup = percent(f[1]);
	else
		errorf("unknown control message: %s", line);
}

static long
etherwrite(Chan *c, void *buf, long n, vlong off)
{
	Ether *e;
	int t;

	USED(off);
	if(c->qid.type & QTDIR)
		error(Eisdir);
	e = ETHER(c->qid.path);
	t = TYPE(c->qid.path);
	if(t == Qdata)
		return datawrite(e, buf, n);
	if(t != Qctl && t != Qectl)
		error(Eperm);
	qlock(&e->lk);
	if(waserror()){
		qunlock(&e->lk);
		nexterror();
	}
	if(t == Qctl)
		ctlwrite(c, buf, n, convctl, c);
	else
		ctlwrite(c, buf, n, etherctl, e);
	poperror();
	qunlock(&e->lk);
	return n;
}

Dev etherdevtab = {
	.dc = 'l',
	.name = "ether",
	.nobig = 1,
	.init = etherinit,
	.attach = etherattach,
	.walk = etherwalk,
	.stat = etherstat,
	.open = etheropen,
	.create = devcreate,
	.close = etherclose,
	.read = etherread,
	.write = etherwrite,
	.remove = devremove,
	.wstat = devwstat,
};
