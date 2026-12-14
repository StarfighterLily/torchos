#include <u.h>
#include <libc.h>
#include "ash.h"

/*
 * snap.c: ash snap (docs/storage.md, "Snapshots"). The tree is walked
 * depth first, each directory's entries in order of name beside the
 * previous snapshot's of the same directory: a file whose qid path, qid
 * version and modification time are what they were keeps its hash
 * without being read. Each directory is stored once its children are,
 * then the root.
 *
 * Left out: /tmp and /n when the tree is /, the arena and its index (and
 * its lock), and what's bound into the tree from another device (a
 * directory whose stat, walked to, isn't the tree's device; a file whose
 * open one isn't). A file or directory that can't be read is left out
 * and said so; the snapshot goes on. Only the arena failing stops it.
 */

typedef struct Snap Snap;
struct Snap {
	Arena	*a;
	u16	type;		/* the tree's device */
	u32	dev;
	int	whole;		/* the tree is / */
	Dir	skip[3];	/* the arena, its index and lock */
	int	nskip;
	uvlong	files;
	uvlong	read;
	int	verbose;
	uchar	*buf;		/* a file's blocks as read */
};

static int storedir(Snap*, char *path, Ent *prev, Ent *out);

static int
byname(const void *a, const void *b)
{
	return strcmp(((Dir*)a)->name, ((Dir*)b)->name);
}

static int
skipped(Snap *s, Dir *d)
{
	int i;

	for(i = 0; i < s->nskip; i++)
		if(d->type == s->skip[i].type && d->dev == s->skip[i].dev && d->qid.path == s->skip[i].qid.path)
			return 1;
	return 0;
}

static void
noskip(Snap *s, char *file)
{
	Dir d;

	if(dirstat(file, &d) == 0){
		d.name = d.uid = d.gid = d.muid = nil;
		s->skip[s->nskip++] = d;
	}
}

/* 0 stored, 1 left out (and said why), -1 the arena failed */
static int
storefile(Snap *s, char *path, Ent *out)
{
	Swriter *w;
	Dir b, e;
	long n;
	int fd, try;

	for(try = 0; ; try++){
		if((fd = open(path, OREAD)) < 0){
			fprint(2, "ash: %s: %r\n", path);
			return 1;
		}
		if(dirfstat(fd, &b) < 0){
			fprint(2, "ash: %s: %r\n", path);
			close(fd);
			return 1;
		}
		if(b.type != s->type || b.dev != s->dev){
			close(fd);
			return 1;
		}
		if((w = swopen(s->a, Tdata)) == nil){
			close(fd);
			return -1;
		}
		while((n = read(fd, s->buf, Blocksize)) > 0)
			if(swrite(w, s->buf, n) < 0){
				swfree(w);
				close(fd);
				return -1;
			}
		if(n < 0 || dirfstat(fd, &e) < 0){
			fprint(2, "ash: %s: %r\n", path);
			swfree(w);
			close(fd);
			return 1;
		}
		close(fd);
		if(e.qid.vers == b.qid.vers || try == 4)
			break;
		swfree(w);
	}
	if(e.qid.vers != b.qid.vers)
		fprint(2, "ash: %s: changed while it was read\n", path);
	out->d.qid = e.qid;
	out->d.mode = e.mode;
	out->d.mtime = e.mtime;
	out->d.length = w->length;
	if(swclose(w, out->hash) < 0)
		return -1;
	s->read++;
	if(s->verbose)
		print("%s\n", path);
	return 0;
}

/* d, an entry of the directory at path, stored in out: 0, 1 or -1 as storefile */
static int
storeent(Snap *s, char *path, Dir *d, Ent *prev, Ent *out)
{
	Dir w;

	if(s->whole && (strcmp(path, "/tmp") == 0 || strcmp(path, "/n") == 0))
		return 1;
	if(skipped(s, d))
		return 1;
	out->d = *d;
	if(d->qid.type & QTDIR){
		/* as walked to: what's bound there isn't this tree's */
		if(dirstat(path, &w) < 0){
			fprint(2, "ash: %s: %r\n", path);
			return 1;
		}
		if(w.type != s->type || w.dev != s->dev)
			return 1;
		if(prev != nil && !(prev->d.qid.type & QTDIR))
			prev = nil;
		return storedir(s, path, prev, out);
	}
	if(prev != nil && !(prev->d.qid.type & QTDIR) && prev->d.qid.path == d->qid.path &&
	   prev->d.qid.vers == d->qid.vers && prev->d.mtime == d->mtime){
		memmove(out->hash, prev->hash, Hashsize);
		out->d.length = prev->d.length;
		return 0;
	}
	return storefile(s, path, out);
}

static int
storedir(Snap *s, char *path, Ent *prev, Ent *out)
{
	char *cpath, *pstrs;
	uchar *buf, *nb;
	Ent *pe, ce, *pm;
	Dir *ents;
	Swriter *w;
	long n, i;
	int fd, np, j, k, r, nbuf, max;

	if((fd = open(path, OREAD)) < 0){
		fprint(2, "ash: %s: %r\n", path);
		return 1;
	}
	n = dirread(fd, &ents);
	close(fd);
	if(n < 0){
		fprint(2, "ash: %s: %r\n", path);
		return 1;
	}
	qsort(ents, n, sizeof ents[0], byname);
	pe = nil;
	pstrs = nil;
	np = 0;
	if(prev != nil && (pe = dirload(s->a, prev, &np, &pstrs)) == nil){
		fprint(2, "ash: %s: the last snapshot's: %r\n", path);
		np = 0;
	}
	r = -1;
	buf = nil;
	nbuf = max = 0;
	cpath = nil;
	j = 0;
	for(i = 0; i < n; i++){
		free(cpath);
		if((cpath = smprint("%s/%s", strcmp(path, "/") == 0 ? "" : path, ents[i].name)) == nil)
			goto out;
		if(strlen(cpath) >= Maxpath){
			fprint(2, "ash: %s: name too long\n", cpath);
			continue;
		}
		while(j < np && strcmp(pe[j].d.name, ents[i].name) < 0)
			j++;
		pm = j < np && strcmp(pe[j].d.name, ents[i].name) == 0 ? &pe[j] : nil;
		memset(&ce, 0, sizeof ce);
		if((k = storeent(s, cpath, &ents[i], pm, &ce)) < 0)
			goto out;
		if(k > 0)
			continue;
		ce.d.atime = ce.d.mtime;
		if(nbuf + Statmax + Hashsize > max){
			max = max*2 + Statmax + Hashsize;
			if((nb = realloc(buf, max)) == nil)
				goto out;
			buf = nb;
		}
		if((k = entpack(&ce, buf + nbuf, max - nbuf)) == 0){
			werrstr("%s: entry won't pack", cpath);
			goto out;
		}
		nbuf += k;
		s->files++;
	}
	if((w = swopen(s->a, Tdir)) == nil)
		goto out;
	if(swrite(w, buf, nbuf) < 0){
		swfree(w);
		goto out;
	}
	if(swclose(w, out->hash) < 0)
		goto out;
	out->d.length = nbuf;
	r = 0;
out:
	free(cpath);
	free(buf);
	free(pe);
	free(pstrs);
	free(ents);
	return r;
}

/* the name a new snapshot gets: today's (UTC), then .1, .2... */
static char*
newname(Root **roots, int nroot, char *name)
{
	char base[32], *s;
	Tm *tm;
	int i, k;

	if(name != nil){
		s = strchr(name, '/');
		if(s == nil || s == name || s[1] == 0 || strchr(s+1, '/') != nil || strcmp(s+1, ".") == 0 ||
		   strcmp(s+1, "..") == 0 || strncmp(name, "./", 2) == 0 || strncmp(name, "../", 3) == 0){
			werrstr("a name is year/day: 2026/1116");
			return nil;
		}
		for(i = 0; i < nroot; i++)
			if(strcmp(roots[i]->name, name) == 0){
				werrstr("%s: already a snapshot", name);
				return nil;
			}
		return strdup(name);
	}
	tm = gmtime(time(nil));
	snprint(base, sizeof base, "%04d/%02d%02d", tm->year, tm->mon+1, tm->mday);
	for(k = 0; ; k++){
		s = k == 0 ? smprint("%s", base) : smprint("%s.%d", base, k);
		if(s == nil)
			return nil;
		for(i = 0; i < nroot; i++)
			if(strcmp(roots[i]->name, s) == 0)
				break;
		if(i == nroot)
			return s;
		free(s);
	}
}

int
snap(Arena *a, char *tree, char *given, int verbose)
{
	char *name, *sys, *text, *lock, *base;
	uchar *rb, rhash[Hashsize];
	Root **roots, *prev, *last;
	Snap s;
	Ent top;
	Dir d;
	int i, nroot, n, k, r;

	r = -1;
	text = nil;
	rb = nil;
	nroot = 0;
	name = nil;
	memset(&top, 0, sizeof top);
	memset(&s, 0, sizeof s);
	s.a = a;
	s.verbose = verbose;
	/* another machine's arena knows this one by the name it was paired as */
	if((sys = a->rfd >= 0 ? strdup(a->source) : sysname()) == nil)
		return -1;
	if((roots = malloc((a->nroot+1) * sizeof *roots)) == nil){
		free(sys);
		return -1;
	}
	for(i = 0; i < a->nroot; i++){
		if((roots[nroot] = rootload(a, a->roots[i])) == nil)
			fprint(2, "ash: %r\n");
		else if(strcmp(roots[nroot]->source, sys) == 0)
			nroot++;
		else
			rootfree(roots[nroot]);
	}
	prev = last = nil;
	for(i = 0; i < nroot; i++){
		last = roots[i];
		if(strcmp(roots[i]->tree, tree) == 0)
			prev = roots[i];
	}
	if((name = newname(roots, nroot, given)) == nil)
		goto out;
	if(dirstat(tree, &d) < 0)
		goto out;
	if(!(d.qid.type & QTDIR)){
		werrstr("%s: not a directory", tree);
		goto out;
	}
	s.type = d.type;
	s.dev = d.dev;
	s.whole = strcmp(tree, "/") == 0;
	top.d = d;
	base = strrchr(tree, '/');
	top.d.name = s.whole ? "/" : base+1;
	if((top.d.uid = strdup(d.uid)) == nil || (top.d.gid = strdup(d.gid)) == nil || (top.d.muid = strdup(d.muid)) == nil)
		goto out;
	top.d.atime = top.d.mtime;
	if(a->rfd < 0){
		noskip(&s, a->file);
		noskip(&s, a->ifile);
		if((lock = smprint("%s.lock", a->ifile)) != nil){
			noskip(&s, lock);
			free(lock);
		}
	}
	if((s.buf = malloc(Blocksize)) == nil)
		goto out;
	if((k = storedir(&s, tree, prev != nil ? &prev->top : nil, &top)) != 0){
		if(k > 0)
			werrstr("%s: can't be read", tree);
		goto out;
	}
	text = smprint("ash root\nname %s\nsource %s\ntree %s\ntime %ld\nprev %s\nfiles %llu\nread %llu\n\n",
		name, sys, tree, time(nil), last != nil ? hashfmt(last->hash) : "none", s.files, s.read);
	if(text == nil || (rb = malloc(Blocksize)) == nil)
		goto out;
	n = strlen(text);
	memmove(rb, text, n);
	if((k = entpack(&top, rb + n, Blocksize - n)) == 0){
		werrstr("root too big");
		goto out;
	}
	if(arenawrite(a, Troot, rb, n + k, rhash) < 0 || arenaaddroot(a, rhash) < 0)
		goto out;
	/* no bytes: they vary with the second the files changed in, which the deflated blocks hold */
	print("%s: %llu file%s, %llu read, %llu new block%s\n", name, s.files, s.files == 1 ? "" : "s",
		s.read, a->nwrite, a->nwrite == 1 ? "" : "s");
	r = 0;
out:
	for(i = 0; i < nroot; i++)
		rootfree(roots[i]);
	free(roots);
	free(top.d.uid);
	free(top.d.gid);
	free(top.d.muid);
	free(s.buf);
	free(text);
	free(rb);
	free(name);
	free(sys);
	return r;
}
