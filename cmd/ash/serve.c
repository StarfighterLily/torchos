#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>
#include "ash.h"

/*
 * serve.c: ash serve (docs/storage.md, "Reading the past"): the
 * snapshots of one source as a read-only tree, /YYYY/MMDD/ and then
 * each snapshot's tree at its own path: a snapshot of /home has a
 * directory home, holding what /home did. A new snapshot shows as soon
 * as the index lists it: the index is read again whenever the top or a
 * year is looked at and it has changed.
 *
 * A fid is a Node: the top, a year, a snapshot, a directory on the way
 * to the snapshot's tree (made up, as the top and the years are), or an
 * entry stored in the arena. Stored files keep their qid's version and
 * type; its path is made unique across snapshots with the snapshot's
 * number, since the mount table tells files apart by qid.
 *
 * After ash prune the index is a new arena's: it's opened again, and a
 * snapshot no longer in it is marked gone, not taken from the list, so
 * the numbers in nodes and qids never come to mean another snapshot.
 */

enum {
	Ntop,
	Nyear,
	Nsnap,
	Npath,
	Nent,
};

typedef struct Snapshot Snapshot;
struct Snapshot {
	Root	*r;
	char	*year;		/* the name's two halves */
	char	*day;
	char	**elem;		/* the tree's path, an element each */
	int	nelem;
	char	*buf;
	int	gone;		/* pruned */
};

typedef struct Node Node;
struct Node {
	int	ref;
	Node	*parent;
	int	kind;
	int	snap;		/* Nsnap and below: which */
	int	elem;		/* Npath: the element it is */
	int	real;		/* e is stored: a directory's entries, or a file's contents */
	Ent	e;		/* e.d is the node's stat, its strings its own */
	char	*strs;
};

typedef struct Faux Faux;
struct Faux {
	Node	*n;
	Ent	*ent;		/* a directory's entries, read at offset 0 */
	int	nent;
	char	*strs;
	int	made;		/* the entries are made up: their qids are already ours */
};

static char Erdonly[] = "file system read-only";
static char Enonexist[] = "file does not exist";
static Arena *arena;
static char *source;
static Snapshot *snaps;
static int nsnap;
static int nseen;		/* the index's roots looked at */
static Node *top;
static char ebuf[ERRMAX];

static char*
lasterr(void)
{
	snprint(ebuf, sizeof ebuf, "%r");
	return ebuf;
}

/* the arena opened again, its snapshots all gone until its index lists them */
static int
reopen(void)
{
	Arena *a;
	int i;

	if((a = arenaopen(arena->file, arena->ifile, 0)) == nil){
		fprint(2, "ash: %r\n");
		return -1;
	}
	arenaclose(arena);
	arena = a;
	for(i = 0; i < nsnap; i++)
		snaps[i].gone = 1;
	nseen = 0;
	return 0;
}

/* a snapshot we had, still in the arena (a prune kept it) */
static int
kept(Root *r)
{
	int i;

	for(i = 0; i < nsnap; i++)
		if(snaps[i].gone && memcmp(snaps[i].r->hash, r->hash, Hashsize) == 0){
			snaps[i].gone = 0;
			return 1;
		}
	return 0;
}

/* the snapshots the index lists that weren't yet */
static void
refresh(void)
{
	Snapshot *s, *ns;
	Root *r;
	char *p, *f[64];
	int n, i;

	if((n = arenarefresh(arena)) < 0 && reopen() == 0)
		n = 1;		/* another arena's index: pruned */
	if(n <= 0 && nseen > 0)
		return;
	for(; nseen < arena->nroot; nseen++){
		if((r = rootload(arena, arena->roots[nseen])) == nil){
			fprint(2, "ash: %r\n");
			continue;
		}
		if(strcmp(r->source, source) != 0 || (p = strchr(r->name, '/')) == nil || kept(r)){
			rootfree(r);
			continue;
		}
		if((ns = realloc(snaps, (nsnap+1) * sizeof *snaps)) == nil){
			rootfree(r);
			return;
		}
		snaps = ns;
		s = &snaps[nsnap];
		memset(s, 0, sizeof *s);
		if((s->buf = malloc(strlen(r->name) + strlen(r->tree) + 2)) == nil){
			rootfree(r);
			return;
		}
		s->r = r;
		strcpy(s->buf, r->name);
		s->year = s->buf;
		s->day = strchr(s->buf, '/');
		*s->day++ = 0;
		p = s->day + strlen(s->day) + 1;
		strcpy(p, r->tree);
		n = getfields(p, f, nelem(f), 1, "/");
		if((s->elem = malloc((n+1) * sizeof *s->elem)) == nil){
			free(s->buf);
			rootfree(r);
			return;
		}
		s->nelem = 0;
		for(i = 0; i < n; i++)
			if(f[i][0] != 0)
				s->elem[s->nelem++] = f[i];
		nsnap++;
	}
}

static Qid
nodeqid(Node *n)
{
	Qid q;

	q.vers = 0;
	q.type = QTDIR;
	switch(n->kind){
	case Ntop:
		q.path = 0;
		break;
	case Nyear:
		q.path = 1ULL<<56 | n->snap;
		break;
	case Nsnap:
		q.path = 2ULL<<56 | n->snap;
		break;
	default:
		q.path = 3ULL<<56 | (u64)n->snap<<16 | n->elem;
		break;
	}
	if(n->real && n->kind != Nsnap){
		q = n->e.d.qid;
		q.path = 1ULL<<63 | (u64)n->snap<<40 | (q.path & ((1ULL<<40)-1));
	}
	return q;
}

static void
decref(Node *n)
{
	Node *p;

	while(n != nil && --n->ref == 0){
		p = n->parent;
		free(n->strs);
		free(n);
		n = p;
	}
}

/* a node under parent, its stat d (strings copied), stored with hash if real */
static Node*
newnode(Node *parent, int kind, int snap, Dir *d, uchar *hash)
{
	Node *n;
	char *s;
	usize len;

	len = strlen(d->name) + strlen(d->uid) + strlen(d->gid) + strlen(d->muid) + 4;
	if((n = mallocz(sizeof *n, 1)) == nil || (s = malloc(len)) == nil){
		free(n);
		return nil;
	}
	n->ref = 1;
	n->parent = parent;
	if(parent != nil)
		parent->ref++;
	n->kind = kind;
	n->snap = snap;
	n->strs = s;
	n->e.d = *d;
	n->e.d.name = strcpy(s, d->name);
	s += strlen(s) + 1;
	n->e.d.uid = strcpy(s, d->uid);
	s += strlen(s) + 1;
	n->e.d.gid = strcpy(s, d->gid);
	s += strlen(s) + 1;
	n->e.d.muid = strcpy(s, d->muid);
	if(hash != nil){
		n->real = 1;
		memmove(n->e.hash, hash, Hashsize);
	}
	return n;
}

/* a made-up directory's stat */
static void
madedir(Dir *d, char *name, long mtime)
{
	memset(d, 0, sizeof *d);
	d->name = name;
	d->uid = d->gid = d->muid = "ash";
	d->mode = DMDIR|0555;
	d->qid.type = QTDIR;
	d->atime = d->mtime = mtime;
}

/*
 * The node for a snapshot's tree's element k, or for k -1 the snapshot
 * itself; stored if it's the tree's top (the snapshot is, for /),
 * made up if it's on the way there.
 */
static Node*
treenode(Node *parent, int snap, int k)
{
	Snapshot *s;
	Node *n;
	Dir d;
	int kind;

	s = &snaps[snap];
	kind = k < 0 ? Nsnap : Npath;
	if(k == s->nelem - 1){
		d = s->r->top.d;
		d.name = k < 0 ? s->day : s->elem[k];
		n = newnode(parent, kind, snap, &d, s->r->top.hash);
	}else{
		madedir(&d, k < 0 ? s->day : s->elem[k], s->r->time);
		n = newnode(parent, kind, snap, &d, nil);
	}
	if(n != nil)
		n->elem = k;
	return n;
}

static Node*
child(Node *n, char *name)
{
	Snapshot *s;
	Ent *e;
	Node *c;
	Dir d;
	char *strs;
	int i, ne;

	switch(n->kind){
	case Ntop:
		refresh();
		for(i = 0; i < nsnap; i++)
			if(!snaps[i].gone && strcmp(snaps[i].year, name) == 0){
				madedir(&d, name, snaps[i].r->time);
				return newnode(n, Nyear, i, &d, nil);
			}
		break;
	case Nyear:
		refresh();
		for(i = nsnap-1; i >= 0; i--)
			if(!snaps[i].gone && strcmp(snaps[i].year, n->e.d.name) == 0 && strcmp(snaps[i].day, name) == 0)
				return treenode(n, i, -1);
		break;
	default:
		s = &snaps[n->snap];
		if(!n->real){
			/* on the way to the tree: one name */
			if(strcmp(s->elem[n->elem+1], name) == 0)
				return treenode(n, n->snap, n->elem+1);
			break;
		}
		if(!(n->e.d.qid.type & QTDIR)){
			werrstr("not a directory");
			return nil;
		}
		if((e = dirload(arena, &n->e, &ne, &strs)) == nil)
			return nil;
		c = nil;
		for(i = 0; i < ne; i++)
			if(strcmp(e[i].d.name, name) == 0){
				if((c = newnode(n, Nent, n->snap, &e[i].d, e[i].hash)) != nil)
					c->e.d.length = e[i].d.length;
				break;
			}
		free(e);
		free(strs);
		if(i == ne)
			werrstr(Enonexist);
		return c;
	}
	werrstr(Enonexist);
	return nil;
}

/* what stat shows of a stored entry: our qid, and a directory's length 0 */
static void
showdir(Node *n, Dir *d)
{
	d->qid = nodeqid(n);
	d->type = 0;
	d->dev = 0;
	d->mode &= DMDIR|0777;
	if(d->qid.type & QTDIR)
		d->length = 0;
}

static Faux*
newfaux(Node *n)
{
	Faux *f;

	f = emalloc9p(sizeof *f);
	f->n = n;
	n->ref++;
	return f;
}

static void
fsattach(Req *r)
{
	if(r->ifcall.aname[0] != 0){
		respond(r, "no such tree");
		return;
	}
	refresh();
	r->fid->aux = newfaux(top);
	r->ofcall.qid = nodeqid(top);
	respond(r, nil);
}

static char*
fsclone(Fid *old, Fid *new)
{
	new->aux = newfaux(((Faux*)old->aux)->n);
	return nil;
}

static char*
fswalk1(Fid *fid, char *name, Qid *qid)
{
	Faux *f;
	Node *n;

	f = fid->aux;
	if(strcmp(name, "..") == 0){
		n = f->n->parent != nil ? f->n->parent : f->n;
		n->ref++;
	}else if((n = child(f->n, name)) == nil)
		return lasterr();
	decref(f->n);
	f->n = n;
	*qid = nodeqid(n);
	return nil;
}

static void
freeents(Faux *f)
{
	int i;

	if(f->made)
		for(i = 0; i < f->nent; i++)
			free(f->ent[i].d.name);
	free(f->ent);
	free(f->strs);
	f->ent = nil;
	f->strs = nil;
	f->nent = 0;
	f->made = 0;
}

static void
fsdestroyfid(Fid *fid)
{
	Faux *f;

	if((f = fid->aux) == nil)
		return;
	freeents(f);
	decref(f->n);
	free(f);
}

static void
fsopen(Req *r)
{
	int mode;

	mode = r->ifcall.mode;
	if((mode&3) == OWRITE || (mode&3) == ORDWR || (mode & (OTRUNC|ORCLOSE))){
		respond(r, Erdonly);
		return;
	}
	r->ofcall.qid = nodeqid(((Faux*)r->fid->aux)->n);
	respond(r, nil);
}

static void
fsrefuse(Req *r)
{
	respond(r, Erdonly);
}

/* a made-up entry of a made-up directory */
static int
madeent(Faux *f, char *name, long mtime, Qid qid)
{
	Ent *e;

	if((f->nent & 15) == 0){
		if((e = realloc(f->ent, (f->nent+16) * sizeof *e)) == nil)
			return -1;
		f->ent = e;
	}
	e = &f->ent[f->nent];
	memset(e, 0, sizeof *e);
	madedir(&e->d, nil, mtime);
	if((e->d.name = strdup(name)) == nil)
		return -1;
	e->d.qid = qid;
	f->nent++;
	return 0;
}

/* the entries of f's directory */
static int
loaddir(Faux *f)
{
	Snapshot *s;
	Node *n, x;
	int i, j;

	freeents(f);
	n = f->n;
	if(n->real){
		f->ent = dirload(arena, &n->e, &f->nent, &f->strs);
		return f->ent != nil ? 0 : -1;
	}
	f->made = 1;
	memset(&x, 0, sizeof x);
	switch(n->kind){
	case Ntop:
		refresh();
		for(i = 0; i < nsnap; i++){
			if(snaps[i].gone)
				continue;
			for(j = 0; j < i; j++)
				if(!snaps[j].gone && strcmp(snaps[j].year, snaps[i].year) == 0)
					break;
			if(j < i)
				continue;
			x.kind = Nyear;
			x.snap = i;
			if(madeent(f, snaps[i].year, snaps[i].r->time, nodeqid(&x)) < 0)
				return -1;
		}
		break;
	case Nyear:
		refresh();
		for(i = 0; i < nsnap; i++)
			if(!snaps[i].gone && strcmp(snaps[i].year, n->e.d.name) == 0){
				x.kind = Nsnap;
				x.snap = i;
				if(madeent(f, snaps[i].day, snaps[i].r->time, nodeqid(&x)) < 0)
					return -1;
				if(snaps[i].nelem == 0){
					/* the tree is /: the snapshot is the tree's top */
					f->ent[f->nent-1].d.qid.type = snaps[i].r->top.d.qid.type;
					f->ent[f->nent-1].d.mode = snaps[i].r->top.d.mode;
				}
			}
		break;
	default:
		s = &snaps[n->snap];
		x.kind = Npath;
		x.snap = n->snap;
		x.elem = n->elem+1;
		x.real = x.elem == s->nelem-1;
		x.e = s->r->top;
		if(madeent(f, s->elem[n->elem+1], s->r->time, nodeqid(&x)) < 0)
			return -1;
		break;
	}
	return 0;
}

static int
dirgen(int i, Dir *d, void *aux)
{
	Faux *f;
	Node x;

	f = aux;
	if(i >= f->nent)
		return -1;
	*d = f->ent[i].d;
	if(!f->made){
		memset(&x, 0, sizeof x);
		x.kind = Nent;
		x.real = 1;
		x.snap = f->n->snap;
		x.e = f->ent[i];
		showdir(&x, d);
	}
	return 0;
}

static void
fsread(Req *r)
{
	Faux *f;
	Node *n;
	long k;

	f = r->fid->aux;
	n = f->n;
	if(r->fid->qid.type & QTDIR){
		if(r->ifcall.offset == 0 && loaddir(f) < 0){
			respond(r, lasterr());
			return;
		}
		dirread9p(r, dirgen, f);
		respond(r, nil);
		return;
	}
	k = sread(arena, Tdata, n->e.hash, n->e.d.length, (uchar*)r->ofcall.data, r->ifcall.count, r->ifcall.offset);
	if(k < 0){
		respond(r, lasterr());
		return;
	}
	r->ofcall.count = k;
	respond(r, nil);
}

static void
fsstat(Req *r)
{
	Node *n;

	n = ((Faux*)r->fid->aux)->n;
	r->d = n->e.d;
	showdir(n, &r->d);
	respond(r, nil);
}

static void
fsstart(Srv *s)
{
	for(int fd = 0; fd < 3; fd++)
		if(fd != s->infd)
			close(fd);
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
serve(Arena *a, char *src, char *mtpt)
{
	Dir d;

	arena = a;
	source = src;
	madedir(&d, "/", 0);
	if((top = newnode(nil, Ntop, 0, &d, nil)) == nil)
		sysfatal("%r");
	refresh();
	postmountsrv(&fs, "ash", mtpt, MREPL);
}
