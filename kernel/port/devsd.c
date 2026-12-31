#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #S, the disks (docs/storage.md, "The storage device"): a directory for
 * each, named by its driver (sdV0), holding ctl and data. data is the whole
 * disk, read and written at any byte offset: here it's cut into whole
 * sectors for the driver, through a buffer of the kernel's, and a write
 * of part of a sector reads the rest first. Every disk starts read-only;
 * writing writable to its ctl allows writes. Each partition (sdpart.c) is
 * a file too, the same but for its own sectors; the table is read when
 * the disk's directory is first looked at, and again when its ctl says
 * partitions.
 *
 * A disk with a write cache may hold what's been written until it's
 * flushed: by fsync of any of the disk's files (a wstat that changes
 * nothing), which is how the block cache asks; when a file opened for
 * writing is closed; when readonly is written to ctl; and as the machine
 * ends. A disk not written since the last flush isn't asked.
 *
 * A disk whose driver can ask it has identify and smart too: its own
 * account of what it is and how it does, as it gives it, asked for at each
 * read. disk/sd (cmd/disk/sd.c) says what's in them.
 *
 * Any file can be a disk: attach, written to sdctl, makes one of it, which
 * is how a disk's driver can be a program (usb/disk, whose file is in the
 * tree it serves). One that's detached is gone for whoever has a file of it
 * open. sdl guards the table; each call keeps the unit it's using.
 */

enum {
	Qtop,
	Qsdctl,
	Qunit,
	Qctl,
	Qdata,
	Qpart,
	Qidentify,
	Qsmart,

	Nunit	= 16,

	Oread	= 0,	/* what a Filedisk's process is to do */
	Owrite,
	Oflush,
	Filecommit = (Sdmaxio + PGSIZE) >> PGSHIFT,
	Filems	= 180000,	/* what it's given: usb/disk's tries at a command and a flush, and some */
	Idlems	= 1000,
};

/* a file's path: the unit, a partition's entry in the table (a GPT may have 8192: sdpart.c), the type */
#define QID(n, p, t)	((u64)((n)+1)<<20 | (u64)(p)<<4 | (t))
#define UNIT(path)	((u32)((path)>>20) - 1)
#define PART(path)	((int)((path)>>4 & 0xFFFF))
#define TYPE(path)	((int)((path) & 15))

extern Dev sddevtab;

static Lock sdl;
static SDunit *units[Nunit];	/* in order of their numbers: those there are first */
static int nunit;
static u32 nextno;
typedef struct Filedisk Filedisk;
static void fileend(Filedisk*);
static char partname[KNAMELEN];	/* what partgen gives devdir, which keeps the pointer (nothing waits between: the big lock, and dirout) */

int
sdadd(SDunit *u)
{
	/* a power of two up to Sdmaxio, so whole sectors fill the buffer sdrw gives bio exactly */
	if(u->secsize == 0 || u->secsize > Sdmaxio || (u->secsize & (u->secsize-1)) != 0){
		print("torch: %s: sectors of %u bytes\n", u->name, u->secsize);
		return -1;
	}
	ilock(&sdl);
	if(nunit >= Nunit){
		iunlock(&sdl);
		print("torch: sd: no room for %s\n", u->name);
		return -1;
	}
	u->ref.ref = 1;
	u->n = nextno++;
	units[nunit++] = u;
	iunlock(&sdl);
	print("torch: %s: %s, %llu sectors of %u bytes%s\n", u->name, u->model, u->sectors, u->secsize,
		u->rdonly ? ", read-only" : "");
	return 0;
}

static void
putunit(SDunit *u)
{
	if(decref(&u->ref) > 0)
		return;
	if(u->file != nil)	/* one that was attached: the others are there for good */
		fileend(u->file);
	free(u->path);
	free(u);
}

/* the disk called name (sdC0), with a reference, or nil */
SDunit*
sdfind(char *name)
{
	SDunit *u;
	int i;

	u = nil;
	ilock(&sdl);
	for(i = 0; i < nunit; i++)
		if(strcmp(units[i]->name, name) == 0){
			u = units[i];
			incref(&u->ref);
		}
	iunlock(&sdl);
	return u;
}

/* the i'th, the same */
static SDunit*
unitat(int i)
{
	SDunit *u;

	u = nil;
	ilock(&sdl);
	if(i >= 0 && i < nunit){
		u = units[i];
		incref(&u->ref);
	}
	iunlock(&sdl);
	return u;
}

/* the one whose file is at path, the same */
static SDunit*
unitof(u64 path)
{
	SDunit *u;
	int i;

	u = nil;
	ilock(&sdl);
	for(i = 0; i < nunit; i++)
		if(units[i]->n == UNIT(path)){
			u = units[i];
			incref(&u->ref);
		}
	iunlock(&sdl);
	return u;
}

/* u's name in devdir's hands, which keeps the pointer: u may go */
static char*
unitname(SDunit *u)
{
	kstrcpy(partname, u->name, sizeof partname);
	return partname;
}

/* the same, or error */
static SDunit*
chanunit(Chan *c)
{
	SDunit *u;

	if((u = unitof(c->qid.path)) == nil)
		error(Ehungup);
	return u;
}

static void
mkqid(Qid *q, u64 path, int type)
{
	q->path = path;
	q->vers = 0;
	q->type = type;
}

/* u->lk held. The partition c is a file of, if it's still where it was when c was found; or error */
static SDpart*
chanpart(Chan *c, SDunit *u)
{
	SDpart *p;

	for(p = u->part; p < u->part + u->npart; p++)
		if(p->slot == PART(c->qid.path) && p->vers == c->qid.vers)
			return p;
	error(Epartvers);
}

/* u's partition k, or the one called name */
static int
partgen(Chan *c, SDunit *u, char *name, int k, Dir *dp)
{
	SDpart *p;
	vlong len;
	Qid q;

	qlock(&u->lk);
	if(waserror()){
		qunlock(&u->lk);
		nexterror();
	}
	if(!u->partsread)
		sdreadparts(u);
	if(name != nil)
		for(k = 0; k < u->npart && strcmp(u->part[k].name, name) != 0; k++)
			;
	if(k < 0 || k >= u->npart){
		poperror();
		qunlock(&u->lk);
		return -1;
	}
	p = &u->part[k];
	mkqid(&q, QID(u->n, p->slot, Qpart), QTFILE);
	q.vers = p->vers;
	kstrcpy(partname, p->name, sizeof partname);
	len = (p->end - p->start) * u->secsize;
	poperror();
	qunlock(&u->lk);
	devdir(c, q, partname, len, eve, 0660, dp);
	return 1;
}

static int unitgen(Chan*, SDunit*, char*, int, Dir*);

static int
sdgen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	SDunit *u;
	Qid q;
	int r;

	USED(tab);
	USED(ntab);
	if(c->qid.path == Qtop || c->qid.path == Qsdctl){
		if(i == DEVDOTDOT){
			mkqid(&q, Qtop, QTDIR);
			devdir(c, q, "#S", 0, eve, DMDIR|0555, dp);
			return 1;
		}
		if(name != nil ? strcmp(name, "sdctl") == 0 : i == 0){
			mkqid(&q, Qsdctl, QTFILE);
			devdir(c, q, "sdctl", 0, eve, 0660, dp);
			return 1;
		}
		u = name != nil ? sdfind(name) : unitat(i-1);
		if(u == nil)
			return -1;
		mkqid(&q, QID(u->n, 0, Qunit), QTDIR);
		unitname(u);
		putunit(u);
		devdir(c, q, partname, 0, eve, DMDIR|0555, dp);
		return 1;
	}
	if((u = unitof(c->qid.path)) == nil)
		return -1;
	if(waserror()){
		putunit(u);
		nexterror();
	}
	r = unitgen(c, u, name, i, dp);
	poperror();
	putunit(u);
	return r;
}

static int
unitgen(Chan *c, SDunit *u, char *name, int i, Dir *dp)
{
	u32 n;
	Qid q;

	n = u->n;
	if(i != DEVDOTDOT && name != nil)
		i = strcmp(name, "ctl") == 0 ? 0 : strcmp(name, "data") == 0 ? 1 :
			strcmp(name, "identify") == 0 ? 2 : strcmp(name, "smart") == 0 ? 3 : 4;
	if(i == DEVDOTDOT){
		if(TYPE(c->qid.path) == Qunit){
			mkqid(&q, Qtop, QTDIR);
			devdir(c, q, "#S", 0, eve, DMDIR|0555, dp);
		}else{
			mkqid(&q, QID(n, 0, Qunit), QTDIR);
			devdir(c, q, unitname(u), 0, eve, DMDIR|0555, dp);
		}
		return 1;
	}
	switch(i){
	case 0:
		mkqid(&q, QID(n, 0, Qctl), QTFILE);
		devdir(c, q, "ctl", 0, eve, 0660, dp);
		return 1;
	case 1:
		mkqid(&q, QID(n, 0, Qdata), QTFILE);
		devdir(c, q, "data", u->sectors * u->secsize, eve, 0660, dp);
		return 1;
	case 2:
		if(u->identify == nil)
			return name != nil ? -1 : 0;
		mkqid(&q, QID(n, 0, Qidentify), QTFILE);
		devdir(c, q, "identify", Sdidlen, eve, 0440, dp);
		return 1;
	case 3:
		if(u->smart == nil)
			return name != nil ? -1 : 0;
		mkqid(&q, QID(n, 0, Qsmart), QTFILE);
		devdir(c, q, "smart", Sdsmartlen, eve, 0440, dp);
		return 1;
	}
	return partgen(c, u, name, i - 4, dp);
}

static Chan*
sdattach(char *spec)
{
	return devattach('S', spec);
}

static Chan*
sdwalk(Chan *c, char *name)
{
	return devwalk(c, name, nil, 0, sdgen);
}

static int
sdstat(Chan *c, uchar *db, int n)
{
	SDunit *u;

	/* a partition's path is its entry in the table, which another partition may have now */
	if(TYPE(c->qid.path) == Qpart){
		u = chanunit(c);
		qlock(&u->lk);
		if(waserror()){
			qunlock(&u->lk);
			putunit(u);
			nexterror();
		}
		chanpart(c, u);
		poperror();
		qunlock(&u->lk);
		putunit(u);
	}
	return devstat(c, db, n, nil, 0, sdgen);
}

static Chan*
sdopen(Chan *c, int omode)
{
	return devopen(c, omode, nil, 0, sdgen);
}

/* u->lk held. What was written is on the disk itself, or error: then the next call asks again. */
static void
flush(SDunit *u)
{
	if(!u->unflushed)
		return;
	if(u->flush != nil)
		u->flush(u);
	u->unflushed = 0;
}

static void
sdflush(SDunit *u)
{
	qlock(&u->lk);
	if(waserror()){
		qunlock(&u->lk);
		nexterror();
	}
	flush(u);
	poperror();
	qunlock(&u->lk);
}

/* the same where there's nobody to give an error to */
static void
trysdflush(SDunit *u)
{
	if(waserror()){
		print("torch: %s: flush: %s\n", u->name, up->errstr);
		return;
	}
	sdflush(u);
	poperror();
}

static void
sdclose(Chan *c)
{
	SDunit *u;

	if((c->flag & COPEN) && (c->mode & 3) != OREAD && TYPE(c->qid.path) >= Qdata && (u = unitof(c->qid.path)) != nil){
		trysdflush(u);
		putunit(u);
	}
}

static void
sdshutdown(void)
{
	SDunit *u;
	int i;

	for(i = 0; (u = unitat(i)) != nil; i++){
		trysdflush(u);
		putunit(u);
	}
}

/* fsync, or refused */
static int
sdwstat(Chan *c, uchar *db, int n)
{
	uchar k[STATFIXLEN];
	SDunit *u;

	if(n != STATFIXLEN || (c->qid.type & QTDIR) || TYPE(c->qid.path) == Qsdctl)
		error(Eperm);
	memmove(k, db, n);
	if(!isnullstat(k, n))
		error(Eperm);
	u = chanunit(c);
	if(waserror()){
		putunit(u);
		nexterror();
	}
	sdflush(u);
	poperror();
	putunit(u);
	return n;
}

/*
 * n bytes of c's file (data, or a partition) at off, to or from buf, in
 * pieces of at most Sdmaxio through a buffer the driver can hand its
 * device: each piece the whole sectors it touches, read first if it's a
 * write of only part of one.
 */
static long
sdrw(Chan *c, SDunit *u, char *buf, long n, vlong off, int write)
{
	uchar *b;
	uvlong size, sec, base;
	long done, k, o;
	u32 ss, nsec;
	SDpart *p;

	ss = u->secsize;
	if(off < 0 || n < 0)
		error(Ebadarg);
	/* no larger than it need be: malloc clears it */
	b = malloc(n < Sdmaxio - 2*(long)ss ? n + 2*ss : Sdmaxio);
	if(b == nil)
		error(Enomem);
	qlock(&u->lk);
	if(waserror()){
		qunlock(&u->lk);
		free(b);
		nexterror();
	}
	if(write && !u->writable)
		error(Ediskro);
	base = 0;
	size = u->sectors * ss;
	if(TYPE(c->qid.path) == Qpart){
		p = chanpart(c, u);
		base = p->start;
		size = (p->end - p->start) * ss;
	}
	if((uvlong)off >= size)
		n = 0;
	else if((uvlong)n > size - off)
		n = size - off;
	for(done = 0; done < n; done += k){
		sec = base + (off + done) / ss;
		o = (off + done) % ss;
		k = Sdmaxio - o;
		if(k > n - done)
			k = n - done;
		nsec = (o + k + ss - 1) / ss;
		if(!write || o != 0 || k % ss != 0)
			u->bio(u, 0, b, nsec, sec);
		if(write){
			memmove(b + o, buf + done, k);
			u->unflushed = 1;	/* even if it fails: part may be there */
			u->bio(u, 1, b, nsec, sec);
		}else
			memmove(buf + done, b + o, k);
	}
	poperror();
	qunlock(&u->lk);
	free(b);
	return n;
}

/*
 * A disk that's a file: a process of its own reads and writes it, through
 * a buffer of its own, so that a note or a kill for whoever wants the disk cuts
 * nothing short, and a server that doesn't answer keeps nobody waiting but that.
 */
struct Filedisk {
	Ref	ref;		/* the unit's, and the process's */
	Chan	*c;
	uchar	*buf;
	Rendez	r;		/* the process, for something to do */
	Rendez	done;		/* whoever asked */
	int	op;
	long	n;
	vlong	off;
	int	busy;		/* it's at it */
	int	dead;		/* it has been at it too long */
	int	end;		/* the unit's gone */
	char	err[ERRMAX];
};

static void
fileput(Filedisk *f)
{
	if(decref(&f->ref) == 0){
		free(f->buf);
		free(f);
		uncommit(Filecommit);
	}
}

/* the unit has gone: its process is to, when it's done */
static void
fileend(Filedisk *f)
{
	f->end = 1;
	wakeup(&f->r);
	fileput(f);
}

static void
fileio(Filedisk *f)
{
	uchar null[STATFIXLEN];
	Chan *c;
	long k, r;

	c = f->c;
	if(f->op == Oflush){
		nullstat(null);
		devtab[c->type]->wstat(c, null, sizeof null);
		return;
	}
	for(k = 0; k < f->n; k += r){
		if(f->op == Owrite)
			r = devtab[c->type]->write(c, f->buf + k, f->n - k, f->off + k);
		else
			r = devtab[c->type]->read(c, f->buf + k, f->n - k, f->off + k);
		if(r <= 0)
			error(Eio);
	}
}

static int
fileasked(void *a)
{
	return ((Filedisk*)a)->busy || ((Filedisk*)a)->end;
}

static int
filedone(void *a)
{
	return !((Filedisk*)a)->busy;
}

static void
fileproc(void *a)
{
	Filedisk *f;

	f = a;
	while(!f->end){
		tsleepkeep(&f->r, fileasked, f, Idlems);
		if(!f->busy)
			continue;
		f->err[0] = 0;
		if(waserror())
			kstrcpy(f->err, up->errstr, sizeof f->err);
		else{
			fileio(f);
			poperror();
		}
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		f->busy = 0;
		wakeup(&f->done);
	}
	if(!waserror()){
		cclose(f->c);
		poperror();
	}
	fileput(f);
}

/* c as a disk: the reference to it is taken */
static Filedisk*
newfiledisk(Chan *c)
{
	Filedisk *f;

	if(commit(Filecommit) < 0)
		error(Enomem);
	f = malloc(sizeof *f);
	if(f == nil || (f->buf = malloc(Sdmaxio)) == nil){
		free(f);
		uncommit(Filecommit);
		error(Enomem);
	}
	f->c = c;
	f->ref.ref = 2;
	if(kproc("sdfile", fileproc, f) == nil){
		f->ref.ref = 1;
		fileput(f);
		error(Enomem);
	}
	return f;
}

/* u->lk held. What's to be written is in f->buf, and what's read will be */
static void
filedo(SDunit *u, int op, long n, vlong off)
{
	Filedisk *f;
	u64 t;

	f = u->ctlr;
	if(f->dead)
		error("disk not answering");
	f->op = op;
	f->n = n;
	f->off = off;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	f->busy = 1;
	wakeup(&f->r);
	for(t = archns(); f->busy && archns() - t < (u64)Filems*1000000; )
		tsleepkeep(&f->done, filedone, f, Filems);
	if(f->busy){
		f->dead = 1;
		error("disk not answering");
	}
	if(f->err[0] != 0)
		error(f->err);
}

static void
filebio(SDunit *u, int write, void *buf, u32 nsec, uvlong sec)
{
	Filedisk *f;
	long n;

	f = u->ctlr;
	n = nsec * u->secsize;
	if(write && !f->dead)
		memmove(f->buf, buf, n);
	filedo(u, write ? Owrite : Oread, n, sec * u->secsize);
	if(!write)
		memmove(buf, f->buf, n);
}

static void
fileflush(SDunit *u)
{
	filedo(u, Oflush, 0, 0);
}

/* sdX and more, as it will stand in a directory */
static void
checkname(char *s)
{
	char *p;

	if(strlen(s) >= KNAMELEN || strncmp(s, "sd", 2) != 0 || s[2] == 0 || strcmp(s, "sdctl") == 0)
		errorf("bad disk name: %s", s);
	for(p = s; *p != 0; p++)
		if(!(*p >= 'a' && *p <= 'z') && !(*p >= 'A' && *p <= 'Z') && !(*p >= '0' && *p <= '9'))
			errorf("bad disk name: %s", s);
}

/* opened to write too, if it can be */
static Chan*
openfile(char *path, int *rdonly)
{
	Chan *c;

	*rdonly = 0;
	if(waserror()){
		*rdonly = 1;
		return namec(path, Aopen, OREAD, 0);
	}
	c = namec(path, Aopen, ORDWR, 0);
	poperror();
	return c;
}

/* is name a disk already, and the one path is here? error if it's another. Where it can't be told, by its name */
static int
already(char *name, char *path)
{
	int rdonly, same;
	SDunit *o;
	Chan *c;

	if((o = sdfind(name)) == nil)
		return 0;
	same = o->file != nil && strcmp(o->path, path) == 0;
	if(same && !waserror()){
		c = openfile(path, &rdonly);
		poperror();
		same = eqchan(c, ((Filedisk*)o->ctlr)->c);
		cclose(c);
	}
	putunit(o);
	if(!same)
		errorf("%s is attached already", name);
	return 1;
}

/* attach name file [sector [model]] */
static void
attach(int nf, char **f)
{
	SDunit *volatile u;
	Chan *volatile c;
	SDunit *o;
	u32 ss;
	char *p;
	int r, rdonly;

	checkname(f[1]);
	ss = 512;
	if(nf > 3)
		for(ss = 0, p = f[3]; *p != 0; p++){
			if(*p < '0' || *p > '9' || ss > Sdmaxio)
				errorf("bad sector size: %s", f[3]);
			ss = ss*10 + (*p - '0');
		}
	if(ss < 512 || ss > Sdmaxio || (ss & (ss-1)) != 0)
		errorf("bad sector size: %s", f[3]);
	if(already(f[1], f[2]))
		return;
	if((u = malloc(sizeof *u)) == nil)
		error(Enomem);
	c = nil;
	u->ref.ref = 1;
	if(waserror()){
		cclose(c);
		putunit(u);
		nexterror();
	}
	u->path = kstrdup(f[2]);
	c = openfile(f[2], &rdonly);
	if((c->qid.type & QTDIR) || devtab[c->type] == &sddevtab)
		errorf("%s can't be a disk", f[2]);
	kstrcpy(u->name, f[1], sizeof u->name);
	kstrcpy(u->model, nf > 4 ? f[4] : "file", sizeof u->model);
	for(p = u->model; *p != 0; p++)
		if(*p < ' ' || *p == 0x7f)
			*p = ' ';
	u->rdonly = rdonly;
	u->secsize = ss;
	u->sectors = (uvlong)chanlen(c) / ss;
	u->bio = filebio;
	u->flush = fileflush;
	if(u->sectors == 0)
		errorf("%s is no size for a disk", f[2]);
	u->ctlr = newfiledisk(c);
	c = nil;
	u->file = u->ctlr;
	/* nothing waits from here: two that attach the same name can't both find it free */
	if((o = sdfind(u->name)) != nil){
		putunit(o);
		errorf("%s is attached already", u->name);
	}
	r = sdadd(u);
	if(r < 0)
		error("too many disks");
	poperror();
}

static void
detach(char *name)
{
	SDunit *u;
	int i;

	if((u = sdfind(name)) == nil)
		errorf("%s isn't attached", name);
	if(u->file == nil){
		putunit(u);
		errorf("%s is the machine's own", name);
	}
	trysdflush(u);
	ilock(&sdl);
	for(i = 0; i < nunit && units[i] != u; i++)
		;
	if(i == nunit){
		iunlock(&sdl);
		putunit(u);		/* somebody else has */
		return;
	}
	for(nunit--; i < nunit; i++)
		units[i] = units[i+1];
	iunlock(&sdl);
	print("torch: %s: detached\n", u->name);
	putunit(u);		/* the table's */
	putunit(u);
}

static void
sdctlctl(void *arg, int nf, char **f, char *line)
{
	USED(arg);
	if(nf >= 3 && nf <= 5 && strcmp(f[0], "attach") == 0)
		attach(nf, f);
	else if(nf == 2 && strcmp(f[0], "detach") == 0)
		detach(f[1]);
	else
		errorf("unknown control message: %s", line);
}

/* s as a word of a command, in rc's quotes; what it took */
static int
quoted(char *buf, int n, char *s)
{
	int k;

	k = snprint(buf, n, "'");
	for(; *s != 0; s++)
		k += snprint(buf+k, n-k, *s == '\'' ? "''" : "%c", *s);
	return k + snprint(buf+k, n-k, "'");
}

/* the commands that attach what's attached */
static long
sdctlread(Chan *c, void *buf, long n, vlong off)
{
	enum { Linesize = 2*Maxpath + 256 };
	SDunit *u;
	char *s;
	long r;
	int i, k;

	if((s = malloc(Nunit * Linesize)) == nil)
		error(Enomem);
	if(waserror()){
		free(s);
		nexterror();
	}
	k = 0;
	for(i = 0; (u = unitat(i)) != nil; i++){
		if(u->file != nil && k < (Nunit-1) * Linesize){
			k += snprint(s+k, Linesize, "attach %s ", u->name);
			k += quoted(s+k, 2*Maxpath, u->path);
			k += snprint(s+k, 64, " %u ", u->secsize);
			k += quoted(s+k, 2*sizeof u->model + 4, u->model);
			k += snprint(s+k, 8, "\n");
		}
		putunit(u);
	}
	r = ctlread(c, buf, n, off, s, "attach name file [sector [model]]\ndetach name\n");
	poperror();
	free(s);
	return r;
}

/* identify or smart: the disk is asked at each read, but not by one past the end */
static long
askread(Chan *c, SDunit *u, void *buf, long n, vlong off)
{
	void (*ask)(SDunit*, uchar*);
	uchar *b;
	long len;

	ask = TYPE(c->qid.path) == Qsmart ? u->smart : u->identify;
	len = TYPE(c->qid.path) == Qsmart ? Sdsmartlen : Sdidlen;
	if(off < 0 || n < 0)
		error(Ebadarg);
	if(off >= len)
		return 0;
	if(n > len - off)
		n = len - off;
	if((b = malloc(len)) == nil)
		error(Enomem);
	qlock(&u->lk);
	if(waserror()){
		qunlock(&u->lk);
		free(b);
		nexterror();
	}
	ask(u, b);
	memmove(buf, b + off, n);
	poperror();
	qunlock(&u->lk);
	free(b);
	return n;
}

static long
unitctlread(Chan*, SDunit*, void*, long, vlong);

static long
sdread(Chan *c, void *buf, long n, vlong off)
{
	SDunit *u;

	if(c->qid.type & QTDIR)
		return devdirread(c, buf, n, nil, 0, sdgen);
	if(TYPE(c->qid.path) == Qsdctl)
		return sdctlread(c, buf, n, off);
	u = chanunit(c);
	if(waserror()){
		putunit(u);
		nexterror();
	}
	switch(TYPE(c->qid.path)){
	case Qctl:
		n = unitctlread(c, u, buf, n, off);
		break;
	case Qidentify:
	case Qsmart:
		n = askread(c, u, buf, n, off);
		break;
	default:
		n = sdrw(c, u, buf, n, off, 0);
	}
	poperror();
	putunit(u);
	return n;
}

static long
unitctlread(Chan *c, SDunit *u, void *buf, long n, vlong off)
{
	char tmp[128 + sizeof u->model + Npart*KNAMELEN];
	int k;

	qlock(&u->lk);
	if(waserror()){
		qunlock(&u->lk);
		nexterror();
	}
	if(!u->partsread)
		sdreadparts(u);
	/* snprint gives what it wrote, so the rest is appended within tmp */
	k = snprint(tmp, sizeof tmp, "# model %s\n# sectors %llu %u\n", u->model, u->sectors, u->secsize);
	if(u->npart > 0){
		k += snprint(tmp+k, sizeof tmp - k, "# partitions");
		for(int i = 0; i < u->npart; i++)
			k += snprint(tmp+k, sizeof tmp - k, " %s", u->part[i].name);
		k += snprint(tmp+k, sizeof tmp - k, "\n");
	}
	if(u->flush != nil)
		k += snprint(tmp+k, sizeof tmp - k, "# write cache\n");
	snprint(tmp+k, sizeof tmp - k, "%s\n", u->writable ? "writable" : "readonly");
	poperror();
	qunlock(&u->lk);
	return ctlread(c, buf, n, off, tmp, "writable\nreadonly\npartitions\n");
}

static void
sdctl(void *arg, int nf, char **f, char *line)
{
	SDunit *u;

	u = arg;
	if(nf == 1 && strcmp(f[0], "writable") == 0){
		if(u->rdonly)
			error("the disk itself is read-only");
		u->writable = 1;
	}else if(nf == 1 && strcmp(f[0], "readonly") == 0){
		u->writable = 0;
		flush(u);
	}else if(nf == 1 && strcmp(f[0], "partitions") == 0)
		sdreadparts(u);
	else
		errorf("unknown control message: %s", line);
}

static long
sdwrite(Chan *c, void *buf, long n, vlong off)
{
	SDunit *u;

	if(c->qid.type & QTDIR)
		error(Eisdir);
	if(TYPE(c->qid.path) == Qsdctl){
		ctlwrite(c, buf, n, sdctlctl, nil);
		return n;
	}
	if(TYPE(c->qid.path) == Qidentify || TYPE(c->qid.path) == Qsmart)
		error(Eperm);
	u = chanunit(c);
	if(waserror()){
		putunit(u);
		nexterror();
	}
	if(TYPE(c->qid.path) != Qctl)
		n = sdrw(c, u, buf, n, off, 1);
	else{
		qlock(&u->lk);		/* writable and the partitions don't change under a write */
		if(waserror()){
			qunlock(&u->lk);
			nexterror();
		}
		ctlwrite(c, buf, n, sdctl, u);
		poperror();
		qunlock(&u->lk);
	}
	poperror();
	putunit(u);
	return n;
}

Dev sddevtab = {
	.dc = 'S',
	.name = "sd",
	.attach = sdattach,
	.walk = sdwalk,
	.stat = sdstat,
	.open = sdopen,
	.create = devcreate,
	.close = sdclose,
	.read = sdread,
	.write = sdwrite,
	.remove = devremove,
	.wstat = sdwstat,
	.shutdown = sdshutdown,
};
