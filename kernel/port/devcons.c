#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #c, the console device (docs/files.md, "Devices"): the console's text
 * and its settings, the raw keyboard, and the small facts about the
 * machine that programs read as files.
 *
 * kbdin is for keyboards whose drivers are programs: what's written is
 * lines as kbd's are, d or u and a key's name. Keys left down when it's
 * closed are let go of. It isn't for a process that may not have #u.
 *
 * Owed: kbmap.
 */

enum {
	Qdir,
	Qcons,
	Qconsctl,
	Qkbd,
	Qkbdin,
	Qnull,
	Qzero,
	Qrandom,
	Qtime,
	Qnsec,
	Qsysname,
	Qowner,
	Qbootargs,
	Qsysstat,
	Qkmesg,
	Qkmesglast,
	Qdrivers,
	Qpid,
	Qppid,

	Numsize	= 12,		/* /dev/pid's width, as Plan 9's */
	Ctlmax	= 256,		/* a write to a ctl file */
	Nkey	= 256,		/* keys, as kbd.c counts them */
};

static Dirtab consdir[] = {
	{".",		{Qdir, 0, QTDIR},	0,	DMDIR|0555},
	{"cons",	{Qcons, 0, QTFILE},	0,	0660},
	{"consctl",	{Qconsctl, 0, QTFILE},	0,	0660},
	{"kbd",		{Qkbd, 0, QTFILE},	0,	0440},
	{"kbdin",	{Qkbdin, 0, QTFILE},	0,	0220},
	{"null",	{Qnull, 0, QTFILE},	0,	0666},
	{"zero",	{Qzero, 0, QTFILE},	0,	0444},
	{"random",	{Qrandom, 0, QTFILE},	0,	0444},
	{"time",	{Qtime, 0, QTFILE},	0,	0664},
	{"nsec",	{Qnsec, 0, QTFILE},	0,	0444},
	{"sysname",	{Qsysname, 0, QTFILE},	0,	0664},
	{"owner",	{Qowner, 0, QTFILE},	0,	0444},
	{"bootargs",	{Qbootargs, 0, QTFILE},	0,	0444},
	{"sysstat",	{Qsysstat, 0, QTFILE},	0,	0664},
	{"kmesg",	{Qkmesg, 0, QTFILE},	0,	0444},
	{"kmesg.last",	{Qkmesglast, 0, QTFILE},	0,	0444},
	{"drivers",	{Qdrivers, 0, QTFILE},	0,	0444},
	{"pid",		{Qpid, 0, QTFILE},	0,	0444},
	{"ppid",	{Qppid, 0, QTFILE},	0,	0444},
};

static char sysname[64] = "torch";
static int consnoteid;		/* ^C goes to this note group: of the last process to open cons to read */
static QLock consrl;		/* one reader of cons at a time: the line discipline has one line */
static QLock kbdrl;
static int kbdopened;
static Lock kbdlock;

/* at interrupt level, from the line discipline */
void
consinterrupt(void)
{
	if(consnoteid != 0)
		postnotepg(consnoteid, "interrupt");
}

static Chan*
consattach(char *spec)
{
	return devattach('c', spec);
}

static Chan*
conswalk(Chan *c, char *name)
{
	return devwalk(c, name, consdir, nelem(consdir), devgen);
}

static int
consstat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, consdir, nelem(consdir), devgen);
}

static Chan*
consopen(Chan *c, int omode)
{
	c = devopen(c, omode, consdir, nelem(consdir), devgen);
	if(c->qid.path == Qcons && c->mode != OWRITE && up->noteid != 0)
		consnoteid = up->noteid;
	if(c->qid.path == Qkbd){
		ilock(&kbdlock);
		if(kbdopened){
			iunlock(&kbdlock);
			c->flag &= ~COPEN;
			error(Einuse);
		}
		kbdopened = 1;
		iunlock(&kbdlock);
		kbdopen();
	}
	if(c->qid.path == Qkbdin){
		/* whoever types at the console isn't confined */
		c->flag &= ~COPEN;
		if(!devunmasked(up, 'u'))
			error(Eperm);
		if((c->aux = malloc(Nkey/8)) == nil)
			error(Enomem);
		c->flag |= COPEN;
	}
	return c;
}

static void
consclose(Chan *c)
{
	if(c->qid.path == Qkbd && (c->flag & COPEN)){
		kbdclose();
		ilock(&kbdlock);
		kbdopened = 0;
		iunlock(&kbdlock);
	}
	if(c->qid.path == Qkbdin && (c->flag & COPEN)){
		for(int i = 0; i < Nkey; i++)
			if(((uchar*)c->aux)[i/8] & 1<<i%8)
				kbdkey(i, 0);
		free(c->aux);
	}
}

/* lines of d or u and a key's name, and whatever else kbd's have after it */
static void
kbdin(uchar *held, char *s)
{
	char *p, *e;
	int k;

	for(; *s != 0; s = *e != 0 ? e+1 : e){
		if((e = strchr(s, '\n')) == nil)
			e = s + strlen(s);
		if((s[0] != 'd' && s[0] != 'u') || s[1] != ' ')
			error(Ebadarg);
		for(p = s+2; p < e && *p != ' '; p++)
			;
		if((k = kbdnamed(s+2, p - (s+2))) < 0)
			errorf("no such key: %s", s+2);
		if(s[0] == 'd')
			held[k/8] |= 1<<k%8;
		else
			held[k/8] &= ~(1<<k%8);
		kbdkey(k, s[0] == 'd');
	}
}

static long
sysstatread(char *buf, long n, vlong off)
{
	enum { Linesize = 256 };	/* a cpu line's ten numbers could be 20 digits each */
	char *tmp;
	usize c, limit, size, nip, unused, nbuf, ndirty;
	long r;
	int k, nimg;

	size = (Maxmach + 4) * Linesize;	/* every CPU's line, then memory, commit, images and blocks */
	tmp = malloc(size);
	if(tmp == nil)
		error(Enomem);
	k = 0;
	for(int i = 0; i < Maxmach; i++){
		if(machs[i] == nil)
			continue;
		k += snprint(tmp + k, size - k, "cpu %d switches %llu interrupts %llu syscalls %llu faults %llu ticks %llu idle %llu tlbflushes %llu biglock waits %llu ms %llu\n",
			i, machs[i]->cs, machs[i]->intr, machs[i]->syscalls, machs[i]->faults, machs[i]->ticks, machs[i]->idle,
			machs[i]->tlbs, machs[i]->bigwaits, machs[i]->bigspin / (cyclefreq/1000));
	}
	k += snprint(tmp + k, size - k, "memory pages %lu free %lu\n", pagestotal(), pagesfree());
	/* what the caches would give back isn't counted as committed: a commit can have it */
	nimg = imagestat(&nip, &unused);
	unused += bcachestat(&nbuf, &ndirty);
	c = committed(&limit);
	c = c > unused ? c - unused : 0;	/* read apart, they can disagree for a moment */
	k += snprint(tmp + k, size - k, "commit limit %lu committed %lu\n", limit, c);
	k += snprint(tmp + k, size - k, "images %d pages %lu\n", nimg, nip);
	snprint(tmp + k, size - k, "blocks %lu dirty %lu\n", nbuf, ndirty);
	if(waserror()){
		free(tmp);
		nexterror();
	}
	r = readstr(off, buf, n, tmp);
	poperror();
	free(tmp);
	return r;
}

static long
consread(Chan *c, void *buf, long n, vlong off)
{
	char tmp[256], *s;
	usize len;
	vlong ns;
	long r;
	int k;

	switch((int)c->qid.path){
	case Qdir:
		return devdirread(c, buf, n, consdir, nelem(consdir), devgen);
	case Qcons:
		qlock(&consrl);
		if(waserror()){
			up->psstate = nil;
			qunlock(&consrl);
			nexterror();
		}
		up->psstate = "Read";
		r = ttyread(buf, n);
		up->psstate = nil;
		poperror();
		qunlock(&consrl);
		if(r < 0)
			error(Eintr);
		return r;
	case Qconsctl:
		ttyctlread(tmp, sizeof tmp);
		return ctlread(c, buf, n, off, tmp, "rawon\nrawoff\necho on|off\nhistory on|off\n");
	case Qkbd:
		qlock(&kbdrl);
		if(waserror()){
			qunlock(&kbdrl);
			nexterror();
		}
		r = kbdread(buf, n);
		poperror();
		qunlock(&kbdrl);
		return r;
	case Qnull:
		return 0;
	case Qzero:
		memset(buf, 0, n);
		return n;
	case Qrandom:
		for(r = 0; r < n; r += k){
			k = n - r < (long)sizeof tmp ? n - r : (long)sizeof tmp;
			randomread((uchar*)tmp, k);
			memmove((char*)buf + r, tmp, k);
			bigbreathe();
		}
		memset(tmp, 0, sizeof tmp);
		return n;
	case Qtime:
		ns = nsec();
		snprint(tmp, sizeof tmp, "%lld %lld %llu %d\n", ns / 1000000000, ns, ticks, HZ);
		return readstr(off, buf, n, tmp);
	case Qnsec:
		return readnum(off, buf, n, nsec(), 21);
	case Qsysname:
		return readstr(off, buf, n, sysname);
	case Qowner:
		return readstr(off, buf, n, eve);
	case Qbootargs:
		return readstr(off, buf, n, bootinfo->cmdline != nil ? bootinfo->cmdline : "");
	case Qsysstat:
		return sysstatread(buf, n, off);
	case Qkmesg:
		r = 0;
		while(r < n && (k = kmesgread(tmp, n - r < (long)sizeof tmp ? n - r : (long)sizeof tmp, off + r)) > 0){
			memmove((char*)buf + r, tmp, k);	/* the user's memory, touched with no lock held */
			r += k;
		}
		return r;
	case Qkmesglast:
		s = lastlog(&len);
		if(s == nil || off < 0 || (usize)off >= len)
			return 0;
		if((usize)(off + n) > len)
			n = len - off;
		memmove(buf, s + off, n);
		return n;
	case Qdrivers:
		k = 0;
		for(int i = 0; devtab[i] != nil; i++)
			k += snprint(tmp + k, sizeof tmp - k, "#%c %s\n", devtab[i]->dc, devtab[i]->name);
		return readstr(off, buf, n, tmp);
	case Qpid:
		return readnum(off, buf, n, up->pid, Numsize);
	case Qppid:
		return readnum(off, buf, n, up->parentpid, Numsize);
	}
	error(Egreg);
}

/* a short write to a control file, as a string */
static char*
ctlstring(char *tmp, void *buf, long n)
{
	if(n >= Ctlmax)
		error(Etoobig);
	memmove(tmp, buf, n);
	tmp[n] = 0;
	return tmp;
}

/* a command written to consctl (docs/files.md, "The ctl grammar") */
static void
consctl(void *arg, int nf, char **f, char *line)
{
	USED(arg);
	if(ttyctl(nf, f) < 0)
		errorf("unknown control message: %s", line);
}

static long
conswrite1(Chan *c, void *buf, long n, vlong off)
{
	char tmp[Ctlmax], *p;
	vlong v;

	USED(off);
	switch((int)c->qid.path){
	case Qcons:
		/* by way of tmp: the user's memory mustn't be touched with the console's lock held */
		for(long k = 0, w; k < n; k += w){
			w = n - k < (long)sizeof tmp ? n - k : (long)sizeof tmp;
			memmove(tmp, (char*)buf + k, w);
			conswrite(tmp, w);
			bigbreathe();		/* a serial line is slow */
		}
		return n;
	case Qconsctl:
		ctlwrite(c, buf, n, consctl, nil);
		return n;
	case Qkbdin:
		kbdin(c->aux, ctlstring(tmp, buf, n));
		return n;
	case Qnull:
		return n;
	case Qtime:
		ctlstring(tmp, buf, n);
		v = 0;
		p = tmp;
		if(*p < '0' || *p > '9')
			error(Ebadarg);
		while(*p >= '0' && *p <= '9'){
			if(p - tmp >= 12)
				error(Ebadarg);		/* past the year 33000: and seconds*1e9 must fit */
			v = v*10 + (*p++ - '0');
		}
		settime(v);
		return n;
	case Qsysname:
		ctlstring(tmp, buf, n);
		if((p = strchr(tmp, '\n')) != nil)
			*p = 0;
		if(tmp[0] == 0 || strlen(tmp) >= sizeof sysname)
			error(Ebadarg);
		kstrcpy(sysname, tmp, sizeof sysname);
		return n;
	case Qsysstat:
		for(int i = 0; i < Maxmach; i++)
			if(machs[i] != nil){
				machs[i]->cs = 0;
				machs[i]->intr = 0;
				machs[i]->syscalls = 0;
				machs[i]->faults = 0;
				machs[i]->idle = 0;
				machs[i]->tlbs = 0;
				machs[i]->bigwaits = 0;
				machs[i]->bigspin = 0;
			}
		return n;
	}
	error(Eperm);
}

Dev consdevtab = {
	.dc = 'c',
	.name = "cons",
	.attach = consattach,
	.walk = conswalk,
	.stat = consstat,
	.open = consopen,
	.create = devcreate,
	.close = consclose,
	.read = consread,
	.write = conswrite1,
	.remove = devremove,
	.wstat = devwstat,
};
