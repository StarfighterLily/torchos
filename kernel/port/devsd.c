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
 * writing writable to its ctl allows writes. Partitions (GPT) come later.
 */

enum {
	Qtop,
	Qunit,
	Qctl,
	Qdata,

	Nunit	= 16,
};

#define QID(n, t)	((u64)((n)+1)<<4 | (t))
#define UNIT(path)	((int)((path)>>4) - 1)
#define TYPE(path)	((int)((path) & 15))

static SDunit *units[Nunit];
static int nunit;		/* units are added at boot, before any process reads this */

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

static void
mkqid(Qid *q, u64 path, int type)
{
	q->path = path;
	q->vers = 0;
	q->type = type;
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
		mkqid(&q, QID(i, Qunit), QTDIR);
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
			mkqid(&q, QID(n, Qunit), QTDIR);
			devdir(c, q, u->name, 0, eve, DMDIR|0555, dp);
		}
		return 1;
	}
	if(name != nil)
		i = strcmp(name, "ctl") == 0 ? 0 : strcmp(name, "data") == 0 ? 1 : -1;
	switch(i){
	case 0:
		mkqid(&q, QID(n, Qctl), QTFILE);
		devdir(c, q, "ctl", 0, eve, 0660, dp);
		return 1;
	case 1:
		mkqid(&q, QID(n, Qdata), QTFILE);
		devdir(c, q, "data", u->sectors * u->secsize, eve, 0660, dp);
		return 1;
	}
	return -1;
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
	return devstat(c, db, n, nil, 0, sdgen);
}

static Chan*
sdopen(Chan *c, int omode)
{
	return devopen(c, omode, nil, 0, sdgen);
}

static void
sdclose(Chan *c)
{
	USED(c);
}

/*
 * n bytes of u's data at off, to or from buf, in pieces of at most Sdmaxio
 * through a buffer the driver can hand its device: each piece the whole
 * sectors it touches, read first if it's a write of only part of one.
 */
static long
sdrw(SDunit *u, char *buf, long n, vlong off, int write)
{
	uchar *b;
	uvlong size, sec;
	long done, k, o;
	u32 ss, nsec;

	ss = u->secsize;
	size = u->sectors * ss;
	if(off < 0 || n < 0)
		error(Ebadarg);
	b = malloc(Sdmaxio);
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
	if((uvlong)off >= size)
		n = 0;
	else if((uvlong)n > size - off)
		n = size - off;
	for(done = 0; done < n; done += k){
		sec = (off + done) / ss;
		o = (off + done) % ss;
		k = Sdmaxio - o;
		if(k > n - done)
			k = n - done;
		nsec = (o + k + ss - 1) / ss;
		if(!write || o != 0 || k % ss != 0)
			u->bio(u, 0, b, nsec, sec);
		if(write){
			memmove(b + o, buf + done, k);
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
	char tmp[256];
	SDunit *u;

	if(c->qid.type & QTDIR)
		return devdirread(c, buf, n, nil, 0, sdgen);
	u = units[UNIT(c->qid.path)];
	if(TYPE(c->qid.path) == Qdata)
		return sdrw(u, buf, n, off, 0);
	snprint(tmp, sizeof tmp, "# model %s\n# sectors %llu %u\n%s\n", u->model, u->sectors, u->secsize,
		u->writable ? "writable" : "readonly");
	return ctlread(c, buf, n, off, tmp, "writable\nreadonly\n");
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
	}else if(nf == 1 && strcmp(f[0], "readonly") == 0)
		u->writable = 0;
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
	if(TYPE(c->qid.path) == Qdata)
		return sdrw(u, buf, n, off, 1);
	qlock(&u->lk);		/* writable doesn't change under a write */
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
	.wstat = devwstat,
};
