#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #k, the kernel's own workings (docs/kernel.md, "Debugging the kernel").
 * So far the profiler: while it's on, each tick on each CPU counts where
 * that CPU was, by function in the kernel and by program outside it. prof
 * reads the counts, most first, a line each, as they were when it was
 * opened; profctl takes prof start, which clears them, and prof stop.
 *
 * A CPU waiting for the big lock is in bigacquire, and one with nothing to
 * do in archidle, so they show. What's done with interrupts off shows as
 * wherever they are next turned on, the tick having waited until then.
 *
 * Owed: trace and tracectl.
 */

enum {
	Qdir,
	Qprof,
	Qprofctl,

	Nprog	= 64,		/* programs counted apart; the rest together */
	Linemax	= 96,
};

static Dirtab kerndir[] = {
	{".",		{Qdir, 0, QTDIR},	0,	DMDIR|0555},
	{"prof",	{Qprof, 0, QTFILE},	0,	0444},
	{"profctl",	{Qprofctl, 0, QTFILE},	0,	0664},
};

static struct {
	QLock	lk;		/* starting, stopping, reading */
	int	on;
	u32	*count;		/* by the kernel's symbols; made at the first start, and kept */
	Lock	l;		/* prog */
	struct {
		char	name[KNAMELEN];
		u32	n;
	} prog[Nprog];
	u32	other;		/* programs past those */
} prof;

/* from the tick, on each CPU */
void
proftick(Ureg *u)
{
	int i;

	if(!__atomic_load_n(&prof.on, __ATOMIC_ACQUIRE))
		return;
	if(uregkernel(u)){
		i = symindex(uregpc(u));
		if(i >= 0)
			__atomic_add_fetch(&prof.count[i], 1, __ATOMIC_RELAXED);
		return;
	}
	ilock(&prof.l);
	for(i = 0; i < Nprog && prof.prog[i].n != 0; i++)
		if(strcmp(prof.prog[i].name, up->name) == 0)
			break;
	if(i == Nprog)
		prof.other++;
	else{
		if(prof.prog[i].n++ == 0)
			kstrcpy(prof.prog[i].name, up->name, KNAMELEN);
	}
	iunlock(&prof.l);
}

static void
start(void)
{
	if(prof.count == nil){
		prof.count = malloc(nsymbols() * sizeof prof.count[0]);
		if(prof.count == nil)
			error(Enomem);
	}
	__atomic_store_n(&prof.on, 0, __ATOMIC_RELEASE);
	memset(prof.count, 0, nsymbols() * sizeof prof.count[0]);
	ilock(&prof.l);
	memset(prof.prog, 0, sizeof prof.prog);
	prof.other = 0;
	iunlock(&prof.l);
	__atomic_store_n(&prof.on, 1, __ATOMIC_RELEASE);
}

typedef struct Count Count;
struct Count {
	char	name[KNAMELEN + 8];	/* a program's, which may change under us */
	const char *fn;			/* or a function's */
	u32	n;
};

/* the counts as text, for an open prof: nil if it hasn't been started */
static char*
proftext(void)
{
	Count *c, t;
	char *s;
	usize size;
	int n, k, j;

	if(prof.count == nil)
		return nil;
	n = 0;
	for(u32 i = 0; i < nsymbols(); i++)
		if(prof.count[i] != 0)
			n++;
	c = malloc((n + Nprog + 1) * sizeof c[0]);
	if(c == nil)
		error(Enomem);
	k = 0;
	for(u32 i = 0; i < nsymbols() && k < n; i++)
		if(prof.count[i] != 0){
			c[k].fn = symbol(i);
			c[k++].n = prof.count[i];
		}
	ilock(&prof.l);
	for(int i = 0; i < Nprog && prof.prog[i].n != 0; i++){
		snprint(c[k].name, sizeof c[k].name, "user %s", prof.prog[i].name);
		c[k++].n = prof.prog[i].n;
	}
	if(prof.other != 0){
		kstrcpy(c[k].name, "user, others", sizeof c[k].name);
		c[k++].n = prof.other;
	}
	iunlock(&prof.l);
	n = k;
	/* most first: an insertion, there being a few hundred at most */
	for(int i = 1; i < n; i++){
		t = c[i];
		for(j = i; j > 0 && c[j-1].n < t.n; j--)
			c[j] = c[j-1];
		c[j] = t;
	}
	size = (usize)n * Linemax + 1;
	s = malloc(size);
	if(s == nil){
		free(c);
		error(Enomem);
	}
	k = 0;
	for(int i = 0; i < n; i++)
		k += snprint(s + k, Linemax, "%8u %s\n", c[i].n, c[i].fn != nil ? c[i].fn : c[i].name);
	free(c);
	return s;
}

static Chan*
kernattach(char *spec)
{
	return devattach('k', spec);
}

static Chan*
kernwalk(Chan *c, char *name)
{
	return devwalk(c, name, kerndir, nelem(kerndir), devgen);
}

static int
kernstat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, kerndir, nelem(kerndir), devgen);
}

static Chan*
kernopen(Chan *c, int omode)
{
	c = devopen(c, omode, kerndir, nelem(kerndir), devgen);
	if(c->qid.path != Qprof)
		return c;
	c->flag &= ~COPEN;	/* until there's nothing left to fail */
	qlock(&prof.lk);
	if(waserror()){
		qunlock(&prof.lk);
		nexterror();
	}
	c->aux = proftext();
	poperror();
	qunlock(&prof.lk);
	c->flag |= COPEN;
	return c;
}

static void
kernclose(Chan *c)
{
	if(c->qid.path == Qprof && (c->flag & COPEN)){
		free(c->aux);
		c->aux = nil;
	}
}

static long
kernread(Chan *c, void *buf, long n, vlong off)
{
	switch((int)c->qid.path){
	case Qdir:
		return devdirread(c, buf, n, kerndir, nelem(kerndir), devgen);
	case Qprof:
		return c->aux != nil ? readstr(off, buf, n, c->aux) : 0;
	case Qprofctl:
		return ctlread(c, buf, n, off, prof.on ? "prof start\n" : "prof stop\n", "prof start|stop\n");
	}
	error(Egreg);
}

static void
profctl(void *arg, int nf, char **f, char *line)
{
	USED(arg);
	if(nf == 2 && strcmp(f[0], "prof") == 0 && strcmp(f[1], "start") == 0)
		start();
	else if(nf == 2 && strcmp(f[0], "prof") == 0 && strcmp(f[1], "stop") == 0)
		__atomic_store_n(&prof.on, 0, __ATOMIC_RELEASE);
	else
		errorf("unknown control message: %s", line);
}

static long
kernwrite(Chan *c, void *buf, long n, vlong off)
{
	USED(off);
	if(c->qid.path != Qprofctl)
		error(Eperm);
	qlock(&prof.lk);
	if(waserror()){
		qunlock(&prof.lk);
		nexterror();
	}
	ctlwrite(c, buf, n, profctl, nil);
	poperror();
	qunlock(&prof.lk);
	return n;
}

Dev kerndevtab = {
	.dc = 'k',
	.name = "kernel",
	.attach = kernattach,
	.walk = kernwalk,
	.stat = kernstat,
	.open = kernopen,
	.create = devcreate,
	.close = kernclose,
	.read = kernread,
	.write = kernwrite,
	.remove = devremove,
	.wstat = devwstat,
};
