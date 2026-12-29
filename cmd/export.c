#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>

/*
 * export -s|-u [-n nsfile] [-r root]: serve the namespace it's started in, as it is then, from root (/) down,
 * over 9P on standard input and output (docs/network.md, "Your machines as
 * one system"; export(8)): what seal runs for a paired machine that imports.
 * An attach's name says which directory under root it wants. With -n, the
 * namespace is a clean one built from nsfile (the peer's profile,
 * /lib/export/NAME) instead.
 *
 * -s says the connection is sealed, as seal's plaintext is; -u is for one
 * that isn't, and refused unless the kernel's command line has devhost.
 *
 * A fid is a path name until it's opened, then an open file too. What may
 * wait (an open, a read, a write) is done by a process of its own, so a
 * read of somebody's keyboard holds up nothing else. As rofs does, each
 * file is given a qid of this server's own, those of the devices under
 * root being alike.
 */

enum {
	Maxpath	= 1024,
	Nhash	= 256,
	Ncmd	= 1024,
};

typedef struct File File;
struct File {
	char	*path;
	int	fd;		/* -1 until opened */
	int	rclose;		/* to be removed when it goes */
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

static char *root = "/";
static char *nsfile;
static Qmap *qmap[Nhash];
static u64 nextqpath;
static Srv fs;

static void
usage(void)
{
	fprint(2, "usage: export -s|-u [-n nsfile] [-r root]\n");
	exits("usage");
}

static char*
lasterr(char *err)
{
	snprint(err, ERRMAX, "%r");
	return err;
}

/* the server's lock held */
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

static void
fixdir(Dir *d)
{
	d->qid = mkqid(d);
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

/* name in the directory dir: -1 if it's too long */
static int
join(char *buf, char *dir, char *name)
{
	return snprint(buf, Maxpath, "%s/%s", strcmp(dir, "/") == 0 ? "" : dir, name) >= Maxpath-1 ? -1 : 0;
}

/* is an attach's name one that can only go down? */
static int
goesdown(char *s)
{
	char *e;

	for(; *s != 0; s = e){
		while(*s == '/')
			s++;
		for(e = s; *e != 0 && *e != '/'; e++)
			;
		if(e - s == 2 && s[0] == '.' && s[1] == '.')
			return 0;
	}
	return 1;
}

static void
fsattach(Req *r)
{
	char path[Maxpath], err[ERRMAX], *a;
	Dir d;

	a = r->ifcall.aname;
	if(!goesdown(a)){
		respond(r, "no such tree");
		return;
	}
	while(*a == '/')
		a++;
	if(*a == 0)
		strecpy(path, path + sizeof path, root);
	else if(join(path, root, a) < 0){
		respond(r, "file name too long");
		return;
	}
	if(dirstat(path, &d) < 0){
		respond(r, lasterr(err));
		return;
	}
	if(!(d.qid.type & QTDIR)){
		respond(r, "not a directory");
		return;
	}
	r->fid->aux = newfile(path);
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
	static char err[ERRMAX];
	char path[Maxpath], *s;
	File *f;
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
		if(join(path, f->path, name) < 0)
			return "file name too long";
	}
	if(dirstat(path, &d) < 0)
		return lasterr(err);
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
	if(f->rclose)
		remove(f->path);
	free(f->ent);
	free(f->path);
	free(f);
}

/* f's file has been opened, as fd: the answer */
static char*
opened(Req *r, File *f, int fd, char *err)
{
	Dir d;

	if(dirfstat(fd, &d) < 0){
		lasterr(err);
		close(fd);
		return err;
	}
	srvlock(&fs);
	f->fd = fd;
	if(r->ifcall.mode & ORCLOSE)
		f->rclose = 1;
	r->ofcall.qid = mkqid(&d);
	srvunlock(&fs);
	return nil;
}

static char*
doopen(Req *r, char *err)
{
	File *f;
	int fd;

	f = r->fid->aux;
	if((fd = open(f->path, r->ifcall.mode & (3|OTRUNC))) < 0)
		return lasterr(err);
	return opened(r, f, fd, err);
}

static char*
docreate(Req *r, char *err)
{
	char path[Maxpath], *e;
	File *f;
	int fd;

	f = r->fid->aux;
	if(*r->ifcall.name == 0 || strcmp(r->ifcall.name, ".") == 0 || strcmp(r->ifcall.name, "..") == 0 ||
	   strchr(r->ifcall.name, '/') != nil)
		return "bad file name";
	if(join(path, f->path, r->ifcall.name) < 0)
		return "file name too long";
	/* 9P's create is of a file that isn't there */
	if((fd = create(path, (r->ifcall.mode & (3|OTRUNC)) | OEXCL, r->ifcall.perm)) < 0)
		return lasterr(err);
	e = opened(r, f, fd, err);
	if(e == nil){
		srvlock(&fs);
		free(f->path);
		f->path = estrdup9p(path);
		srvunlock(&fs);
	}
	return e;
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

static char*
doread(Req *r, char *err)
{
	File *f;
	Dir *ent;
	long n;

	f = r->fid->aux;
	if(r->fid->qid.type & QTDIR){
		/* a read from the start reads the directory again */
		if(r->ifcall.offset == 0){
			ent = nil;
			if(seek(f->fd, 0, 0) < 0 || (n = dirread(f->fd, &ent)) < 0)
				return lasterr(err);
			srvlock(&fs);
			free(f->ent);
			f->ent = ent;
			f->nent = n;
			srvunlock(&fs);
		}
		srvlock(&fs);
		dirread9p(r, dirgen, f);
		srvunlock(&fs);
		return nil;
	}
	if((n = pread(f->fd, r->ofcall.data, r->ifcall.count, r->ifcall.offset)) < 0)
		return lasterr(err);
	r->ofcall.count = n;
	return nil;
}

static char*
dowrite(Req *r, char *err)
{
	File *f;
	long n;

	f = r->fid->aux;
	if((n = pwrite(f->fd, r->ifcall.data, r->ifcall.count, r->ifcall.offset)) < 0)
		return lasterr(err);
	r->ofcall.count = n;
	return nil;
}

static char*
doremove(Req *r, char *err)
{
	File *f;

	f = r->fid->aux;
	f->rclose = 0;
	return remove(f->path) < 0 ? lasterr(err) : nil;
}

static char*
dostat(Req *r, char *err)
{
	File *f;
	int n;

	f = r->fid->aux;
	n = f->fd >= 0 ? dirfstat(f->fd, &r->d) : dirstat(f->path, &r->d);
	if(n < 0)
		return lasterr(err);
	srvlock(&fs);
	fixdir(&r->d);
	srvunlock(&fs);
	return nil;
}

static char*
dowstat(Req *r, char *err)
{
	char dir[Maxpath], path[Maxpath], *s;
	File *f;
	int n;

	f = r->fid->aux;
	n = f->fd >= 0 ? dirfwstat(f->fd, &r->d) : dirwstat(f->path, &r->d);
	if(n < 0)
		return lasterr(err);
	if(r->d.name[0] != 0 && (s = strrchr(f->path, '/')) != nil){
		/* renamed: that's where it is now */
		strecpy(dir, dir + sizeof dir, f->path);
		dir[s - f->path] = 0;
		if(join(path, dir[0] != 0 ? dir : "/", r->d.name) == 0){
			srvlock(&fs);
			free(f->path);
			f->path = estrdup9p(path);
			srvunlock(&fs);
		}
	}
	return nil;
}

static void
fsopen(Req *r)
{
	srvwork(r, doopen);
}

static void
fscreate(Req *r)
{
	srvwork(r, docreate);
}

static void
fsread(Req *r)
{
	srvwork(r, doread);
}

static void
fswrite(Req *r)
{
	srvwork(r, dowrite);
}

static void
fsremove(Req *r)
{
	srvwork(r, doremove);
}

static void
fsstat(Req *r)
{
	srvwork(r, dostat);
}

static void
fswstat(Req *r)
{
	srvwork(r, dowstat);
}

static Srv fs = {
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
};

/*
 * The console sends ^C to the note group of whoever opened /dev/cons last,
 * which, under carry, is this export opening it for the far end: the
 * interrupt is the program's there (carry passes it on), not ours. A read
 * waiting for the console still returns interrupted, as it would locally.
 */
static char *notes[] = {"interrupt", nil};

/* does the kernel's command line allow what isn't sealed? */
static int
devhost(void)
{
	char cmd[Ncmd], *f[64];
	int fd, n, i;

	if((fd = open("#c/bootargs", OREAD)) < 0)
		return 0;
	n = read(fd, cmd, sizeof cmd - 1);
	close(fd);
	if(n <= 0)
		return 0;
	cmd[n] = 0;
	n = getfields(cmd, f, nelem(f), 1, " \t\n");
	for(i = 0; i < n; i++)
		if(strncmp(f[i], "devhost=", 8) == 0)
			return 1;
	return 0;
}

void
main(int argc, char **argv)
{
	int unsealed, sealed;
	Dir d;

	argv0 = "export";
	unsealed = sealed = 0;
	ARGBEGIN{
	case 'u':
		unsealed = 1;
		break;
	case 's':
		sealed = 1;
		break;
	case 'n':
		nsfile = EARGF(usage());
		break;
	case 'r':
		root = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	if(argc != 0 || root[0] != '/' || sealed == unsealed)
		usage();
	if(unsealed && !devhost())
		sysfatal("unsealed, and the command line has no devhost=");
	/* as it is now: the one it's started in may come to have this export's own tree in it */
	rfork(RFNAMEG);
	if(nsfile != nil && newns(nil, nsfile) < 0)
		sysfatal("%s: %r", nsfile);
	unmount(nil, "/fd");	/* this process's own: the connection is among them (fd(3)) */
	if(dirstat(root, &d) < 0)
		sysfatal("%s: %r", root);
	fs.notes = notes;
	fs.infd = 0;
	fs.outfd = 1;
	srv(&fs);
	exits(nil);
}
