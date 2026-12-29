#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>

/*
 * rofs: a read-only view of a directory (docs/files.md, "Confining a
 * program"), on lib9p, for sandbox -ro. Reads go through to the tree as
 * the server's own copy of the namespace shows it, taken when it started,
 * mount points included; every change is refused.
 *
 *	rofs [-i | -s name | -m mtpt] dir
 *
 * -s posts the server as /srv/name; -m mounts it at mtpt. With neither,
 * it's mounted over dir itself. -i serves 9P on standard input, in this
 * process, for a program that started it and mounts the other end
 * itself (sandbox; Plan 9's ramfs -i).
 *
 * A fid is a path name, walked again by each operation. The files under
 * dir come from many devices, whose qids may be the same (#R's root and
 * ramfs's are both path 0), and the mount table tells files apart by qid:
 * so each (type, dev, qid.path) seen gets a qid path of rofs's own.
 */

enum {
	Maxpath	= 1024,	/* the longest path name served */
	Nhash	= 256,
};

typedef struct File File;
struct File {
	char	*path;
	int	fd;		/* -1 until opened */
	Dir	*ent;		/* a directory's entries, read again at offset 0 */
	long	nent;
};

typedef struct Qmap Qmap;
struct Qmap {
	u16	type;
	u32	dev;
	u64	path;
	u64	qpath;		/* ours */
	Qmap	*next;
};

static char Erdonly[] = "file system read-only";
static char *root;
static Qmap *qmap[Nhash];
static u64 nextqpath;
static char ebuf[ERRMAX];

static void
usage(void)
{
	fprint(2, "usage: rofs [-i | -s name | -m mtpt] dir\n");
	exits("usage");
}

/* the error of the call that just failed, in a buffer that lasts until the next */
static char*
lasterr(void)
{
	snprint(ebuf, sizeof ebuf, "%r");
	return ebuf;
}

static Qid
mkqid(Dir *d)
{
	Qmap *q;
	Qid qid;
	uint h;

	h = (d->qid.path ^ d->qid.path>>32 ^ d->dev*31 ^ d->type*977) % Nhash;
	for(q = qmap[h]; q != nil; q = q->next)
		if(q->path == d->qid.path && q->dev == d->dev && q->type == d->type)
			break;
	if(q == nil){
		q = emalloc9p(sizeof *q);
		q->type = d->type;
		q->dev = d->dev;
		q->path = d->qid.path;
		q->qpath = nextqpath++;
		q->next = qmap[h];
		qmap[h] = q;
	}
	qid = d->qid;
	qid.path = q->qpath;
	return qid;
}

/* d as rofs shows it: its own qid, and nothing writable */
static void
fixdir(Dir *d)
{
	d->qid = mkqid(d);
	d->mode &= ~0222;
	d->type = 0;
	d->dev = 0;
}

static File*
newfile(char *path)
{
	File *f;

	f = emalloc9p(sizeof *f);
	f->path = estrdup9p(path);
	f->fd = -1;
	return f;
}

static void
fsattach(Req *r)
{
	Dir d;

	if(r->ifcall.aname[0] != 0){
		respond(r, "no such tree");
		return;
	}
	if(dirstat(root, &d) < 0){
		respond(r, lasterr());
		return;
	}
	r->fid->aux = newfile(root);
	r->ofcall.qid = mkqid(&d);
	respond(r, nil);
}

static char*
fsclone(Fid *old, Fid *new)
{
	new->aux = newfile(((File*)old->aux)->path);
	return nil;
}

static char*
fswalk1(Fid *fid, char *name, Qid *qid)
{
	File *f;
	char path[Maxpath], *s;
	Dir d;

	f = fid->aux;
	if(strcmp(name, "..") == 0){
		/* by name, and never above the root */
		strecpy(path, path + sizeof path, f->path);
		if(strcmp(path, root) != 0 && (s = strrchr(path, '/')) != nil)
			*(s == path ? s+1 : s) = 0;
	}else{
		if(*name == 0 || strcmp(name, ".") == 0 || strchr(name, '/') != nil)
			return "file does not exist";
		if(snprint(path, sizeof path, "%s/%s", strcmp(f->path, "/") == 0 ? "" : f->path, name) >= (int)sizeof path - 1)
			return "file name too long";
	}
	if(dirstat(path, &d) < 0)
		return lasterr();
	free(f->path);
	f->path = estrdup9p(path);
	*qid = mkqid(&d);
	return nil;
}

static void
fsdestroyfid(Fid *fid)
{
	File *f;

	if((f = fid->aux) == nil)
		return;
	if(f->fd >= 0)
		close(f->fd);
	free(f->ent);
	free(f->path);
	free(f);
}

static void
fsopen(Req *r)
{
	File *f;
	Dir d;
	int mode, fd;

	f = r->fid->aux;
	mode = r->ifcall.mode;
	if((mode&3) == OWRITE || (mode&3) == ORDWR || (mode & (OTRUNC|ORCLOSE))){
		respond(r, Erdonly);
		return;
	}
	if((fd = open(f->path, mode&3)) < 0){
		respond(r, lasterr());
		return;
	}
	if(dirfstat(fd, &d) < 0){
		close(fd);
		respond(r, lasterr());
		return;
	}
	f->fd = fd;
	r->ofcall.qid = mkqid(&d);
	respond(r, nil);
}

static void
fsrefuse(Req *r)
{
	respond(r, Erdonly);
}

static int
dirgen(int i, Dir *d, void *aux)
{
	File *f;

	f = aux;
	if(i >= f->nent)
		return -1;
	*d = f->ent[i];
	fixdir(d);
	return 0;
}

static void
fsread(Req *r)
{
	File *f;
	long n;

	f = r->fid->aux;
	if(r->fid->qid.type & QTDIR){
		/* a read from the start reads the directory again */
		if(r->ifcall.offset == 0){
			free(f->ent);
			f->ent = nil;
			f->nent = 0;
			if(seek(f->fd, 0, 0) < 0 || (n = dirread(f->fd, &f->ent)) < 0){
				respond(r, lasterr());
				return;
			}
			f->nent = n;
		}
		dirread9p(r, dirgen, f);
		respond(r, nil);
		return;
	}
	if((n = pread(f->fd, r->ofcall.data, r->ifcall.count, r->ifcall.offset)) < 0){
		respond(r, lasterr());
		return;
	}
	r->ofcall.count = n;
	respond(r, nil);
}

static void
fsstat(Req *r)
{
	File *f;
	int n;

	f = r->fid->aux;
	n = f->fd >= 0 ? dirfstat(f->fd, &r->d) : dirstat(f->path, &r->d);
	if(n < 0){
		respond(r, lasterr());
		return;
	}
	fixdir(&r->d);
	respond(r, nil);
}

/*
 * The server keeps the namespace postmountsrv (or, with -i, its
 * starter) copied for it, without its own mount. Its standard files are
 * its caller's, perhaps a pipe someone waits to see closed.
 */
static void
fsstart(Srv *s)
{
	for(int fd = 0; fd < 3; fd++)
		if(fd != s->infd)
			close(fd);
	unmount(nil, "/fd");	/* this process's own, its connection among them (fd(3)); the namespace is its own too */
}

static Srv fs = {
	.start = fsstart,
	.attach = fsattach,
	.walk1 = fswalk1,
	.clone = fsclone,
	.open = fsopen,
	.create = fsrefuse,
	.read = fsread,
	.write = fsrefuse,
	.remove = fsrefuse,
	.stat = fsstat,
	.wstat = fsrefuse,
	.destroyfid = fsdestroyfid,
};

void
main(int argc, char **argv)
{
	char *name, *mtpt, path[Maxpath];
	Dir d;
	int fd, iflag;

	name = nil;
	mtpt = nil;
	iflag = 0;
	ARGBEGIN{
	case 'i':
		iflag = 1;
		break;
	case 's':
		name = EARGF(usage());
		break;
	case 'm':
		mtpt = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	if(argc != 1 || (iflag && (name != nil || mtpt != nil)))
		usage();
	/* served by the name it has now, which a relative one may not be in the server */
	if((fd = open(argv[0], OREAD)) < 0)
		sysfatal("%s: %r", argv[0]);
	if(dirfstat(fd, &d) < 0 || fd2path(fd, path, sizeof path) < 0)
		sysfatal("%s: %r", argv[0]);
	if(!(d.qid.type & QTDIR))
		sysfatal("%s: not a directory", argv[0]);
	close(fd);
	root = estrdup9p(path);
	if(iflag){
		fs.infd = fs.outfd = 0;
		fsstart(&fs);
		srv(&fs);
		exits(nil);
	}
	if(name == nil && mtpt == nil)
		mtpt = argv[0];
	/* MCREATE: a create is refused by rofs, saying why */
	postmountsrv(&fs, name, mtpt, MREPL|MCREATE);
	exits(nil);
}
