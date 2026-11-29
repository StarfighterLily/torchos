#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>
#include <fat.h>

/*
 * fatfs: a file server for FAT12, FAT16 and FAT32 (docs/storage.md, "FAT";
 * fatfs(4)), after Plan 9's dossrv. The file system is libfat's; this is
 * its 9P.
 *
 *	fatfs [-r] [-s name] device [mtpt]
 *
 * device is a partition, or any file. It's posted as /srv/name (fat. and
 * the device's name if not given: fat.sdC0esp for /dev/sdC0/esp) and
 * mounted at mtpt, if there is one; -r changes nothing.
 */

typedef struct Faux Faux;
struct Faux {
	Fnode	*n;
	int	wrote;		/* opened to write, or created: synced when clunked */

	/* a directory's read: its i'th file is the one at or after entry idx0, the next at or after idx1 */
	long	i;
	u32	idx0;
	u32	idx1;
	char	name[Fnamemax+1];	/* the i'th's */
	int	failed;		/* and why is in the error string */
};

static Fat fat;
static int devfd;
static char owner[] = "torch";
static char err[ERRMAX];

static void
usage(void)
{
	fprint(2, "usage: fatfs [-r] [-s name] device [mtpt]\n");
	exits("usage");
}

static int
devio(Fat *f, int write, void *buf, long n, vlong off)
{
	uchar *p;
	long k;

	USED(f);
	for(p = buf; n > 0; p += k, off += k, n -= k){
		k = write ? pwrite(devfd, p, n, off) : pread(devfd, p, n, off);
		if(k < 0)
			return -1;
		if(k == 0){
			werrstr("i/o error: past the device's end");
			return -1;
		}
	}
	return 0;
}

static int
devflush(Fat *f)
{
	USED(f);
	return fsync(devfd);
}

static u32
now(void)
{
	return time(nil);
}

static char*
lasterr(void)
{
	err[0] = 0;
	errstr(err, sizeof err);
	return err;
}

/* respond with what a libfat call returned: less than 0 is the error string */
static void
answer(Req *r, int v)
{
	respond(r, v < 0 ? lasterr() : nil);
}

static Faux*
newaux(Fnode *n)
{
	Faux *a;

	a = emalloc9p(sizeof *a);
	a->n = n;
	return a;
}

static Fnode*
node(Fid *f)
{
	return ((Faux*)f->aux)->n;
}

static void
fillqid(Qid *q, u64 path, u32 vers, int isdir)
{
	q->path = path;
	q->vers = vers;
	q->type = isdir ? QTDIR : QTFILE;
}

static void
nodeqid(Fnode *n, Qid *q)
{
	fillqid(q, n->path, n->vers, n->isdir);
}

static void
filldir(Dir *d, u64 path, u32 vers, int attr, u32 size, u32 mtime, u32 atime, char *name)
{
	memset(d, 0, sizeof *d);
	fillqid(&d->qid, path, vers, attr & Adir);
	d->mode = attr & Adir ? DMDIR|0777 : attr & Ardonly ? 0555 : 0777;
	d->length = attr & Adir ? 0 : size;
	d->mtime = mtime;
	d->atime = atime;
	d->name = name;
	d->uid = d->gid = d->muid = owner;
}

static void
fsattach(Req *r)
{
	if(r->ifcall.aname[0] != 0){
		respond(r, "no such tree");
		return;
	}
	r->fid->aux = newaux(fatref(fat.root));
	nodeqid(fat.root, &r->ofcall.qid);
	respond(r, nil);
}

static char*
fsclone(Fid *old, Fid *new)
{
	new->aux = newaux(fatref(node(old)));
	return nil;
}

static char*
fswalk1(Fid *fid, char *name, Qid *qid)
{
	Faux *a;
	Fnode *n;

	a = fid->aux;
	if((n = fatwalk(&fat, a->n, name)) == nil)
		return lasterr();
	fatput(&fat, a->n);
	a->n = n;
	nodeqid(n, qid);
	return nil;
}

static void
fsdestroyfid(Fid *fid)
{
	Faux *a;

	if((a = fid->aux) == nil)
		return;
	fatput(&fat, a->n);
	if(a->wrote && fatsync(&fat) < 0)
		fprint(2, "fatfs: %r\n");
	free(a);
	fid->aux = nil;
}

static void
fsopen(Req *r)
{
	Faux *a;
	int mode;

	a = r->fid->aux;
	mode = r->ifcall.mode;
	if(a->n->gone){
		respond(r, "file does not exist");
		return;
	}
	if((mode & 3) == OWRITE || (mode & 3) == ORDWR || (mode & OTRUNC)){
		if(a->n->attr & Ardonly){
			respond(r, "permission denied");
			return;
		}
		if(fat.rdonly){
			respond(r, "file system read-only");
			return;
		}
		if((mode & OTRUNC) && fatresize(&fat, a->n, 0) < 0){
			answer(r, -1);
			return;
		}
		a->wrote = 1;
	}
	nodeqid(a->n, &r->ofcall.qid);
	respond(r, nil);
}

static void
fscreate(Req *r)
{
	Faux *a;
	Fnode *n;
	u32 perm;

	a = r->fid->aux;
	perm = r->ifcall.perm;
	if((perm & DMDIR) && (r->ifcall.mode & 3) != OREAD){
		respond(r, "is a directory");
		return;
	}
	if(perm & (DMAPPEND|DMEXCL)){
		respond(r, "FAT has no append-only or exclusive files");
		return;
	}
	if((n = fatcreate(&fat, a->n, r->ifcall.name, (perm & DMDIR) != 0, !(perm & 0200))) == nil){
		answer(r, -1);
		return;
	}
	fatput(&fat, a->n);
	a->n = n;
	a->wrote = !n->isdir;
	nodeqid(n, &r->ofcall.qid);
	respond(r, nil);
}

/* dirread9p asks for the files in order, and for one that didn't fit again */
static int
dirgen(int i, Dir *d, void *aux)
{
	Faux *a;
	Fent e;
	u64 path;
	u32 vers;
	int r;

	a = aux;
	if(a->failed)
		return -1;
	if(i == a->i + 1){
		a->i = i;
		a->idx0 = a->idx1;
	}
	a->idx1 = a->idx0;
	if((r = fatdirread(&fat, a->n, &a->idx1, &e, &path, &vers)) != 1){
		a->failed = r < 0;
		return -1;
	}
	strecpy(a->name, a->name + sizeof a->name, e.name);
	filldir(d, path, vers, e.attr, e.size, e.mtime, e.atime, a->name);
	return 0;
}

static void
fsread(Req *r)
{
	Faux *a;
	long n;

	a = r->fid->aux;
	if(a->n->isdir){
		a->failed = 0;
		if(r->ifcall.offset == 0){
			a->i = 0;
			a->idx0 = a->idx1 = 0;
		}
		dirread9p(r, dirgen, a);
		answer(r, a->failed && r->ofcall.count == 0 ? -1 : 0);
		return;
	}
	n = fatread(&fat, a->n, r->ofcall.data, r->ifcall.count, r->ifcall.offset);
	r->ofcall.count = n < 0 ? 0 : n;
	answer(r, n < 0 ? -1 : 0);
}

static void
fswrite(Req *r)
{
	long n;

	n = fatwrite(&fat, node(r->fid), r->ifcall.data, r->ifcall.count, r->ifcall.offset);
	r->ofcall.count = n < 0 ? 0 : n;
	answer(r, n < 0 ? -1 : 0);
}

static void
fsremove(Req *r)
{
	answer(r, fatremove(&fat, node(r->fid)));
}

static void
fsstat(Req *r)
{
	Fnode *n;

	n = node(r->fid);
	filldir(&r->d, n->path, n->vers, n->attr, n->size, n->mtime, n->atime, n->name);
	respond(r, nil);
}

/* the name, the length, the time, and of the mode the owner's w; a stat that changes nothing is fsync's */
static void
fswstat(Req *r)
{
	Fnode *n;
	Dir *d;

	n = node(r->fid);
	d = &r->d;
	if(n->gone){
		respond(r, "file does not exist");
		return;
	}
	if((d->uid[0] != 0 && strcmp(d->uid, owner) != 0) || (d->gid[0] != 0 && strcmp(d->gid, owner) != 0)){
		respond(r, "permission denied");
		return;
	}
	if(d->mode != (u32)~0){
		if((d->mode & DMDIR) != (n->isdir ? DMDIR : 0)){
			respond(r, "can't change a directory to a file or back");
			return;
		}
		if(d->mode & (DMAPPEND|DMEXCL)){
			respond(r, "FAT has no append-only or exclusive files");
			return;
		}
		if(n->isdir && !(d->mode & 0200)){
			respond(r, "FAT has no read-only directories");
			return;
		}
	}
	if(n->isdir && d->length != ~0LL && d->length != 0){
		respond(r, "is a directory");
		return;
	}
	/* the name first: it's what's likely to be refused */
	if(d->name[0] != 0 && strcmp(d->name, n->name) != 0 && fatrename(&fat, n, d->name) < 0)
		goto fail;
	if(!n->isdir && d->length != ~0LL && fatresize(&fat, n, d->length) < 0)
		goto fail;
	if(d->mode != (u32)~0 && fatsetrdonly(&fat, n, !(d->mode & 0200)) < 0)
		goto fail;
	if(d->mtime != (u32)~0 && fatsettime(&fat, n, d->mtime) < 0)
		goto fail;
	answer(r, fatsync(&fat));
	return;
fail:
	answer(r, -1);
}

/* the server needs no names (see ramfs), only its device */
static void
fsstart(Srv *s)
{
	USED(s);
	rfork(RFCNAMEG);
}

static void
fsend(Srv *s)
{
	USED(s);
	fatclose(&fat);
}

static Srv fs = {
	.start = fsstart,
	.attach = fsattach,
	.walk1 = fswalk1,
	.clone = fsclone,
	.open = fsopen,
	.create = fscreate,
	.read = fsread,
	.write = fswrite,
	.remove = fsremove,
	.stat = fsstat,
	.wstat = fswstat,
	.destroyfid = fsdestroyfid,
	.end = fsend,
};

/* fat.sdC0esp for /dev/sdC0/esp, fat.x.img for /tmp/x.img */
static char*
srvname(char *dev)
{
	char *p, *q, *s;

	p = strrchr(dev, '/');
	if(p == nil)
		return smprint("fat.%s", dev);
	if(strncmp(dev, "/dev/", 5) == 0)
		q = dev + 5;
	else if(strncmp(dev, "#S/", 3) == 0)
		q = dev + 3;
	else
		return smprint("fat.%s", p+1);
	if((s = smprint("fat.%s", q)) == nil)
		return nil;
	for(p = q = s; *p != 0; p++)
		if(*p != '/')
			*q++ = *p;
	*q = 0;
	return s;
}

void
main(int argc, char **argv)
{
	char *name;
	Dir d;

	name = nil;
	ARGBEGIN{
	case 'r':
		fat.rdonly = 1;
		break;
	case 's':
		name = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	if(argc != 1 && argc != 2)
		usage();
	if(name == nil && (name = srvname(argv[0])) == nil)
		sysfatal("out of memory");
	if(fat.rdonly)
		devfd = open(argv[0], OREAD);
	else if((devfd = open(argv[0], ORDWR)) < 0 && (devfd = open(argv[0], OREAD)) >= 0)
		fat.rdonly = 1;
	if(devfd < 0 || dirfstat(devfd, &d) < 0)
		sysfatal("%s: %r", argv[0]);
	fat.length = d.length;
	fat.io = devio;
	fat.flush = devflush;
	fat.now = now;
	if(fatopen(&fat) < 0)
		sysfatal("%s: %r", argv[0]);
	if(fat.wasdirty)
		fprint(2, "fatfs: %s: not unmounted cleanly\n", argv[0]);
	postmountsrv(&fs, name, argc == 2 ? argv[1] : nil, MREPL|MCREATE);
	exits(nil);
}
