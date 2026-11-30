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
 */

enum {
	Qtop,
	Qunit,
	Qctl,
	Qdata,
	Qpart,

	Nunit	= 16,
};

/* a file's path: the unit, a partition's index, the type */
#define QID(n, p, t)	((u64)((n)+1)<<16 | (u64)(p)<<4 | (t))
#define UNIT(path)	((int)((path)>>16) - 1)
#define PART(path)	((int)((path)>>4 & 0xFFF))
#define TYPE(path)	((int)((path) & 15))

static SDunit *units[Nunit];
static int nunit;		/* units are added at boot, before any process reads this */
static char partname[KNAMELEN];	/* what partgen gives devdir, which keeps the pointer (nothing waits between: the big lock, and dirout) */

int
sdadd(SDunit *u)
{
	/* a power of two up to Sdmaxio, so whole sectors fill the buffer sdrw gives bio exactly */
	if(u->secsize == 0 || u->secsize > Sdmaxio || (u->secsize & (u->secsize-1)) != 0){
		print("torch: %s: sectors of %u bytes\n", u->name, u->secsize);
		return -1;
	}
	if(nunit >= Nunit){
		print("torch: sd: no room for %s\n", u->name);
		return -1;
	}
	u->n = nunit;
	units[nunit++] = u;
	print("torch: %s: %s, %llu sectors of %u bytes%s\n", u->name, u->model, u->sectors, u->secsize,
		u->rdonly ? ", read-only" : "");
	return 0;
}

/* the disk called name (sdC0), or nil */
SDunit*
sdfind(char *name)
{
	int i;

	for(i = 0; i < nunit; i++)
		if(strcmp(units[i]->name, name) == 0)
			return units[i];
	return nil;
}

static void
mkqid(Qid *q, u64 path, int type)
{
	q->path = path;
	q->vers = 0;
	q->type = type;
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
	mkqid(&q, QID(u->n, k, Qpart), QTFILE);
	q.vers = u->partvers;
	kstrcpy(partname, p->name, sizeof partname);
	len = (p->end - p->start) * u->secsize;
	poperror();
	qunlock(&u->lk);
	devdir(c, q, partname, len, eve, 0660, dp);
	return 1;
}

static int
sdgen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	SDunit *u;
	Qid q;
	int n;

	USED(tab);
	USED(ntab);
	if(c->qid.path == Qtop){
		if(i == DEVDOTDOT){
			mkqid(&q, Qtop, QTDIR);
			devdir(c, q, "#S", 0, eve, DMDIR|0555, dp);
			return 1;
		}
		if(name != nil)
			for(i = 0; i < nunit && strcmp(units[i]->name, name) != 0; i++)
				;
		if(i >= nunit)
			return -1;
		mkqid(&q, QID(i, 0, Qunit), QTDIR);
		devdir(c, q, units[i]->name, 0, eve, DMDIR|0555, dp);
		return 1;
	}
	n = UNIT(c->qid.path);
	u = units[n];
	if(i == DEVDOTDOT){
		if(TYPE(c->qid.path) == Qunit){
			mkqid(&q, Qtop, QTDIR);
			devdir(c, q, "#S", 0, eve, DMDIR|0555, dp);
		}else{
			mkqid(&q, QID(n, 0, Qunit), QTDIR);
			devdir(c, q, u->name, 0, eve, DMDIR|0555, dp);
		}
		return 1;
	}
	if(name != nil && strcmp(name, "ctl") == 0)
		i = 0;
	else if(name != nil && strcmp(name, "data") == 0)
		i = 1;
	switch(i){
	case 0:
		mkqid(&q, QID(n, 0, Qctl), QTFILE);
		devdir(c, q, "ctl", 0, eve, 0660, dp);
		return 1;
	case 1:
		mkqid(&q, QID(n, 0, Qdata), QTFILE);
		devdir(c, q, "data", u->sectors * u->secsize, eve, 0660, dp);
		return 1;
	}
	return partgen(c, u, name, i - 2, dp);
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
	int stale;

	/* a partition's path is its index in the table, which another partition may have now */
	if(TYPE(c->qid.path) == Qpart){
		u = units[UNIT(c->qid.path)];
		qlock(&u->lk);
		stale = c->qid.vers != u->partvers;
		qunlock(&u->lk);
		if(stale)
			error(Epartvers);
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
	if((c->flag & COPEN) && (c->mode & 3) != OREAD && TYPE(c->qid.path) >= Qdata)
		trysdflush(units[UNIT(c->qid.path)]);
}

static void
sdshutdown(void)
{
	int i;

	for(i = 0; i < nunit; i++)
		trysdflush(units[i]);
}

/* fsync, or refused */
static int
sdwstat(Chan *c, uchar *db, int n)
{
	uchar k[STATFIXLEN];

	if(n != STATFIXLEN || (c->qid.type & QTDIR))
		error(Eperm);
	memmove(k, db, n);
	if(!isnullstat(k, n))
		error(Eperm);
	sdflush(units[UNIT(c->qid.path)]);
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
		if(c->qid.vers != u->partvers || PART(c->qid.path) >= u->npart)
			error(Epartvers);
		p = &u->part[PART(c->qid.path)];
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

static long
sdread(Chan *c, void *buf, long n, vlong off)
{
	SDunit *u;
	char tmp[128 + sizeof u->model + Npart*KNAMELEN];
	int k;

	if(c->qid.type & QTDIR)
		return devdirread(c, buf, n, nil, 0, sdgen);
	u = units[UNIT(c->qid.path)];
	if(TYPE(c->qid.path) != Qctl)
		return sdrw(c, u, buf, n, off, 0);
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
	u = units[UNIT(c->qid.path)];
	if(TYPE(c->qid.path) != Qctl)
		return sdrw(c, u, buf, n, off, 1);
	qlock(&u->lk);		/* writable and the partitions don't change under a write */
	if(waserror()){
		qunlock(&u->lk);
		nexterror();
	}
	ctlwrite(c, buf, n, sdctl, u);
	poperror();
	qunlock(&u->lk);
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
