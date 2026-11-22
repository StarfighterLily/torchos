#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>

/*
 * ramfs: a file system in memory (docs/files.md, "File servers"),
 * Plan 9's, on lib9p: /tmp. Files and directories with 9P's owner bits
 * (only the owner's mean anything, D7), DMAPPEND and DMEXCL. A file
 * removed while open stays until its last fid goes.
 *
 *	ramfs [-s name] [-m mtpt]
 *
 * -s posts the server as /srv/name; -m mounts it (-c, creates allowed) at
 * mtpt. With neither, it's mounted at /tmp. The process that serves is a
 * child in a note group of its own; ramfs itself returns at once.
 */

enum {
	Maxfile	= 64*1024*1024,	/* the most one file may hold */
};

typedef struct Node Node;
struct Node {
	char	*name;
	Qid	qid;
	u32	mode;
	u32	atime;
	u32	mtime;
	char	*data;
	vlong	len;
	vlong	cap;
	Node	*parent;
	Node	*child;		/* a directory's, newest first */
	Node	*sib;
	int	ref;		/* fids on it */
	int	nopen;		/* for DMEXCL */
	int	gone;		/* removed: freed with its last fid */
};

static Node *root;
static u64 nextpath;
static char owner[] = "torch";

static void
usage(void)
{
	fprint(2, "usage: ramfs [-s name] [-m mtpt]\n");
	exits("usage");
}

static u32
now(void)
{
	return time(nil);
}

static Node*
newnode(Node *dir, char *name, u32 mode)
{
	Node *n;

	n = mallocz(sizeof *n, 1);
	if(n == nil)
		return nil;
	if((n->name = strdup(name)) == nil){
		free(n);
		return nil;
	}
	n->mode = mode;
	n->qid.path = nextpath++;
	n->qid.type = mode & DMDIR ? QTDIR : mode & DMAPPEND ? QTAPPEND : mode & DMEXCL ? QTEXCL : QTFILE;
	n->atime = n->mtime = now();
	n->parent = dir != nil ? dir : n;
	if(dir != nil){
		n->sib = dir->child;
		dir->child = n;
		dir->mtime = n->mtime;
		dir->qid.vers++;
	}
	return n;
}

static void
freenode(Node *n)
{
	free(n->name);
	free(n->data);
	free(n);
}

static void
decref(Node *n)
{
	if(--n->ref == 0 && n->gone)
		freenode(n);
}

static void
unlink(Node *n)
{
	Node **l;

	for(l = &n->parent->child; *l != nil; l = &(*l)->sib)
		if(*l == n){
			*l = n->sib;
			break;
		}
	n->parent->mtime = now();
	n->parent->qid.vers++;
	n->gone = 1;
}

static Node*
lookup(Node *dir, char *name)
{
	for(Node *n = dir->child; n != nil; n = n->sib)
		if(strcmp(n->name, name) == 0)
			return n;
	return nil;
}

/* may the owner do what mode (OREAD, OWRITE, ORDWR, OEXEC) asks of n? */
static int
allowed(Node *n, int mode)
{
	static int need[] = {[OREAD] = 0400, [OWRITE] = 0200, [ORDWR] = 0600, [OEXEC] = 0100};
	int want;

	want = need[mode & 3];
	return (n->mode & want) == (u32)want;
}

static int
badname(char *s)
{
	return *s == 0 || strcmp(s, ".") == 0 || strcmp(s, "..") == 0 || strchr(s, '/') != nil;
}

static void
fillstat(Node *n, Dir *d)
{
	memset(d, 0, sizeof *d);
	d->qid = n->qid;
	d->mode = n->mode;
	d->atime = n->atime;
	d->mtime = n->mtime;
	d->length = n->mode & DMDIR ? 0 : n->len;
	d->name = n->name;
	d->uid = d->gid = d->muid = owner;
}

static void
fsattach(Req *r)
{
	if(r->ifcall.aname[0] != 0){
		respond(r, "no such tree");
		return;
	}
	r->fid->aux = root;
	root->ref++;
	r->ofcall.qid = root->qid;
	respond(r, nil);
}

static char*
fsclone(Fid *old, Fid *new)
{
	Node *n;

	n = old->aux;
	new->aux = n;
	n->ref++;
	return nil;
}

static char*
fswalk1(Fid *fid, char *name, Qid *qid)
{
	Node *dir, *n;

	dir = fid->aux;
	if(dir->gone)
		return "file does not exist";
	if(!allowed(dir, OEXEC))
		return "permission denied";
	n = strcmp(name, "..") == 0 ? dir->parent : lookup(dir, name);
	if(n == nil)
		return "file does not exist";
	n->ref++;
	decref(dir);
	fid->aux = n;
	*qid = n->qid;
	return nil;
}

static void
fsdestroyfid(Fid *fid)
{
	Node *n;

	if((n = fid->aux) == nil)
		return;
	if(fid->omode != -1)
		n->nopen--;
	decref(n);
}

static void
fsopen(Req *r)
{
	Node *n;
	int mode;

	n = r->fid->aux;
	mode = r->ifcall.mode;
	if(n->gone){
		respond(r, "file does not exist");
		return;
	}
	if(!allowed(n, mode & 3) || ((mode & OTRUNC) && !allowed(n, OWRITE))){
		respond(r, "permission denied");
		return;
	}
	if((n->mode & DMEXCL) && n->nopen > 0){
		respond(r, "file in use");
		return;
	}
	if((mode & OTRUNC) && !(n->mode & DMAPPEND) && n->len > 0){
		n->len = 0;
		n->mtime = now();
		n->qid.vers++;
	}
	n->nopen++;
	r->ofcall.qid = n->qid;
	respond(r, nil);
}

static void
fscreate(Req *r)
{
	Node *dir, *n;
	u32 perm;

	dir = r->fid->aux;
	perm = r->ifcall.perm;
	if(dir->gone){
		respond(r, "file does not exist");
		return;
	}
	if(badname(r->ifcall.name)){
		respond(r, "bad file name");
		return;
	}
	if(!allowed(dir, OWRITE)){
		respond(r, "permission denied");
		return;
	}
	if(lookup(dir, r->ifcall.name) != nil){
		respond(r, "file already exists");
		return;
	}
	if((perm & DMDIR) && (r->ifcall.mode & 3) != OREAD){
		respond(r, "is a directory");
		return;
	}
	/* the directory's bits limit the new file's, as Plan 9's */
	if(perm & DMDIR)
		perm &= ~0777 | (dir->mode & 0777);
	else
		perm &= ~0666 | (dir->mode & 0666);
	if((n = newnode(dir, r->ifcall.name, perm)) == nil){
		respond(r, "out of memory");
		return;
	}
	n->ref++;
	n->nopen++;
	decref(dir);
	r->fid->aux = n;
	r->ofcall.qid = n->qid;
	respond(r, nil);
}

static int
dirgen(int i, Dir *d, void *aux)
{
	Node *n;

	for(n = ((Node*)aux)->child; n != nil && i > 0; n = n->sib)
		i--;
	if(n == nil)
		return -1;
	fillstat(n, d);
	return 0;
}

static void
fsread(Req *r)
{
	Node *n;

	n = r->fid->aux;
	n->atime = now();
	if(n->mode & DMDIR)
		dirread9p(r, dirgen, n);
	else
		readbuf(r, n->data, n->len);
	respond(r, nil);
}

/* room for len bytes, the new ones zero; an error, or nil */
static char*
grow(Node *n, vlong len)
{
	char *d;
	vlong cap;

	if(len > Maxfile)
		return "file too big";
	if(len > n->cap){
		cap = n->cap ? n->cap : 1024;
		while(cap < len)
			cap *= 2;
		if(cap > Maxfile)
			cap = Maxfile;
		if((d = realloc(n->data, cap)) == nil)
			return "out of memory";
		n->data = d;
		n->cap = cap;
	}
	if(len > n->len)
		memset(n->data + n->len, 0, len - n->len);
	n->len = len;
	return nil;
}

static void
fswrite(Req *r)
{
	Node *n;
	vlong off, end;
	char *e;

	n = r->fid->aux;
	off = n->mode & DMAPPEND ? n->len : r->ifcall.offset;
	end = off + r->ifcall.count;
	if(off < 0 || end < off){
		respond(r, "bad offset");
		return;
	}
	if(end > n->len && (e = grow(n, end)) != nil){
		respond(r, e);
		return;
	}
	memmove(n->data + off, r->ifcall.data, r->ifcall.count);
	n->mtime = now();
	n->qid.vers++;
	r->ofcall.count = r->ifcall.count;
	respond(r, nil);
}

static void
fsremove(Req *r)
{
	Node *n;

	n = r->fid->aux;
	if(n == root){
		respond(r, "permission denied");
		return;
	}
	if(n->gone){
		respond(r, "file does not exist");
		return;
	}
	if(!allowed(n->parent, OWRITE)){
		respond(r, "permission denied");
		return;
	}
	if(n->child != nil){
		respond(r, "directory not empty");
		return;
	}
	unlink(n);
	respond(r, nil);
}

static void
fsstat(Req *r)
{
	fillstat(r->fid->aux, &r->d);
	respond(r, nil);
}

/* what may change: the name, the mode (but not DMDIR), the length of a file, mtime */
static void
fswstat(Req *r)
{
	Node *n, *x;
	Dir *d;
	char *e, *name;

	n = r->fid->aux;
	d = &r->d;
	if(n->gone){
		respond(r, "file does not exist");
		return;
	}
	if((d->uid[0] != 0 && strcmp(d->uid, owner) != 0) || (d->gid[0] != 0 && strcmp(d->gid, owner) != 0)){
		respond(r, "permission denied");
		return;
	}
	if(d->mode != (u32)~0 && (d->mode & DMDIR) != (n->mode & DMDIR)){
		respond(r, "can't change a directory to a file or back");
		return;
	}
	if(d->length != ~0LL && d->length != n->len && (n->mode & DMDIR)){
		respond(r, "is a directory");
		return;
	}
	if(d->name[0] != 0 && strcmp(d->name, n->name) != 0){
		if(n == root || badname(d->name)){
			respond(r, "bad file name");
			return;
		}
		if(!allowed(n->parent, OWRITE)){
			respond(r, "permission denied");
			return;
		}
		if((x = lookup(n->parent, d->name)) != nil && x != n){
			respond(r, "file already exists");
			return;
		}
	}
	/* checked: now change it, the length first since only it can fail */
	if(d->length != ~0LL && d->length != n->len){
		if(d->length < 0){
			respond(r, "bad length");
			return;
		}
		if(d->length < n->len)
			n->len = d->length;
		else if((e = grow(n, d->length)) != nil){
			respond(r, e);
			return;
		}
		n->qid.vers++;
	}
	if(d->name[0] != 0 && strcmp(d->name, n->name) != 0){
		if((name = strdup(d->name)) == nil){
			respond(r, "out of memory");
			return;
		}
		free(n->name);
		n->name = name;
		n->parent->qid.vers++;
	}
	if(d->mode != (u32)~0){
		n->mode = d->mode;
		n->qid.type = (n->qid.type & QTDIR) | (n->mode & DMAPPEND ? QTAPPEND : 0) | (n->mode & DMEXCL ? QTEXCL : 0);
	}
	if(d->mtime != (u32)~0)
		n->mtime = d->mtime;
	respond(r, nil);
}

/*
 * The server needs no names, and a copy of the namespace it was started
 * in would hold every server mounted there, which then never sees its end.
 */
static void
fsstart(Srv *s)
{
	USED(s);
	rfork(RFCNAMEG);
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
};

void
main(int argc, char **argv)
{
	char *name, *mtpt;

	name = nil;
	mtpt = nil;
	ARGBEGIN{
	case 's':
		name = EARGF(usage());
		break;
	case 'm':
		mtpt = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	if(argc != 0)
		usage();
	if(name == nil && mtpt == nil)
		mtpt = "/tmp";
	root = newnode(nil, "/", DMDIR|0777);
	if(root == nil)
		sysfatal("out of memory");
	postmountsrv(&fs, name, mtpt, MREPL|MCREATE);
	exits(nil);
}
