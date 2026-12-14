#include <u.h>
#include <libc.h>
#include "ash.h"

/*
 * prune.c: ash prune (docs/storage.md, "Removing snapshots"). The
 * snapshots a policy keeps are copied into a new arena, each block as
 * it's stored (not deflated again), children before what points at them,
 * so a directory found already copied has everything under it there too.
 * The new arena (a new id) is then swapped in; the old one is never
 * edited in place, and a crash anywhere leaves one whole arena, the old
 * or the new, that the next writer takes up (pruneresume).
 *
 * Hearth, as Plan 9, won't rename a file over another, so a file is
 * put in another's place by removing that one, then renaming. Each new
 * arena is made under a name ending .new and renamed without it when
 * it's whole: that's the moment it's the arena, and from there the
 * next writer finishes the swap. A file arena is made as
 * ARENA.prune.new, its index INDEX.prune; ARENA.prune takes the old
 * arena's place, then INDEX.prune the index's. A partition can't be
 * renamed: its new arena is made in a file beside the index,
 * INDEX.arena.new, which as INDEX.arena is copied onto the partition;
 * INDEX.prune takes the index's place, and INDEX.arena is removed.
 */

typedef struct Rule Rule;
struct Rule {
	int	kind;
	long	n;		/* how many; -1: all */
};

enum {
	Klast,
	Kdaily,
	Kweekly,
	Kmonthly,
	Kyearly,
	Kall,
	Maxrule	= 8,
};

static char *kinds[] = {
	[Klast] = "last",
	[Kdaily] = "daily",
	[Kweekly] = "weekly",
	[Kmonthly] = "monthly",
	[Kyearly] = "yearly",
	[Kall] = "all",
};

typedef struct Snapr Snapr;
struct Snapr {
	Root	*r;
	int	order;		/* in the arena */
	int	keep;
};

/* rules: "daily 30, weekly 52, monthly all" */
static int
parsekeep(char *s, Rule *rule)
{
	char *buf, *c[Maxrule+1], *f[3];
	int nc, i, k, nr;

	if((buf = strdup(s)) == nil)
		return -1;
	nc = getfields(buf, c, nelem(c), 1, ",");
	nr = 0;
	for(i = 0; i < nc; i++){
		k = tokenize(c[i], f, nelem(f));
		if(k == 0 && nc == 1)
			break;
		if(nr == Maxrule || k < 1 || k > 2)
			goto bad;
		for(rule[nr].kind = 0; rule[nr].kind < (int)nelem(kinds); rule[nr].kind++)
			if(strcmp(f[0], kinds[rule[nr].kind]) == 0)
				break;
		if(rule[nr].kind == (int)nelem(kinds) || (rule[nr].kind == Kall) != (k == 1))
			goto bad;
		rule[nr].n = -1;
		if(k == 2 && strcmp(f[1], "all") != 0){
			rule[nr].n = strtol(f[1], &s, 10);
			if(*s != 0 || s == f[1] || rule[nr].n < 0)
				goto bad;
		}
		nr++;
	}
	if(nr == 0)
		goto bad;
	free(buf);
	return nr;
bad:
	free(buf);
	werrstr("a policy is rules like daily 30, weekly 52, monthly all, yearly all, last 10, or all");
	return -1;
}

/* the period a time falls in, for a rule: UTC, weeks from Monday */
static long
period(int kind, long t, long order)
{
	Tm *tm;
	long day;

	day = t / 86400;
	switch(kind){
	case Kdaily:
		return day;
	case Kweekly:
		return (day + 3) / 7;	/* 1970-01-01 was a Thursday */
	case Kmonthly:
		tm = gmtime(t);
		return tm->year * 12 + tm->mon;
	case Kyearly:
		tm = gmtime(t);
		return tm->year;
	}
	return order;		/* last: each its own */
}

static int
sameseries(Snapr *x, Snapr *y)
{
	return strcmp(x->r->source, y->r->source) == 0 && strcmp(x->r->tree, y->r->tree) == 0;
}

/* by series, then newest first */
static int
byseries(const void *a, const void *b)
{
	Snapr *x, *y;
	int c;

	x = (Snapr*)a;
	y = (Snapr*)b;
	if((c = strcmp(x->r->source, y->r->source)) != 0 || (c = strcmp(x->r->tree, y->r->tree)) != 0)
		return c;
	if(x->r->time != y->r->time)
		return x->r->time > y->r->time ? -1 : 1;
	return y->order - x->order;
}

/*
 * The rules applied to one series (a source's snapshots of one tree),
 * newest first: each keeps the newest of each of the last n periods
 * that have a snapshot. What any rule keeps is kept.
 */
static void
keepseries(Snapr *s, int n, Rule *rule, int nr)
{
	long p, last, seen;
	int i, k;

	for(k = 0; k < nr; k++){
		if(rule[k].kind == Kall){
			for(i = 0; i < n; i++)
				s[i].keep = 1;
			continue;
		}
		seen = 0;
		last = -1;
		for(i = 0; i < n && (rule[k].n < 0 || seen < rule[k].n); i++){
			p = period(rule[k].kind, s[i].r->time, i);
			if(seen > 0 && p == last)
				continue;
			s[i].keep = 1;
			last = p;
			seen++;
		}
	}
}

/* every snapshot's keep set, a series at a time */
static void
choose(Snapr *s, int n, Rule *rule, int nr)
{
	int i, k;

	qsort(s, n, sizeof *s, byseries);
	for(i = 0; i < n; i = k){
		for(k = i+1; k < n && sameseries(&s[i], &s[k]); k++)
			;
		keepseries(&s[i], k - i, rule, nr);
	}
}

static int
byorder(const void *a, const void *b)
{
	return ((Snapr*)a)->order - ((Snapr*)b)->order;
}

/*
 * Copying. A block is copied after the blocks it points at, and one the
 * new arena has already is a tree already copied.
 */
static uchar ptrs[Maxdepth+1][Blocksize];

static int
copyblocks(Arena *from, Arena *to, int type, uchar *hash, int d)
{
	int n, i;

	if(indexfind(to, hash) >= 0)
		return 0;
	if(d == 0)
		return arenacopy(from, hash, type, to);
	if((n = arenaread(from, hash, Tpointer, ptrs[d], Blocksize)) < 0)
		return -1;
	for(i = 0; i + Hashsize <= n; i += Hashsize)
		if(copyblocks(from, to, type, ptrs[d] + i, d-1) < 0)
			return -1;
	return arenacopy(from, hash, Tpointer, to);
}

static int
copyent(Arena *from, Arena *to, Ent *e)
{
	char *strs;
	Ent *ents;
	int i, ne, r;

	if(!(e->d.qid.type & QTDIR))
		return copyblocks(from, to, Tdata, e->hash, depth(e->d.length));
	if(indexfind(to, e->hash) >= 0)
		return 0;
	if((ents = dirload(from, e, &ne, &strs)) == nil)
		return -1;
	r = 0;
	for(i = 0; i < ne && r == 0; i++)
		r = copyent(from, to, &ents[i]);
	free(ents);
	free(strs);
	if(r < 0)
		return -1;
	return copyblocks(from, to, Tdir, e->hash, depth(e->d.length));
}

/* the kept snapshots into the new arena, in the order they were taken */
static int
copyall(Arena *from, Arena *to, Snapr *s, int n)
{
	vlong off;
	int i;

	for(i = 0; i < n; i++){
		if(!s[i].keep)
			continue;
		if(copyent(from, to, &s[i].r->top) < 0){
			werrstr("%s %s %s: %r", s[i].r->name, s[i].r->source, s[i].r->tree);
			return -1;
		}
		if(arenacopy(from, s[i].r->hash, Troot, to) < 0 || (off = indexfind(to, s[i].r->hash)) < 0)
			return -1;
		if(arenaroot(to, off) < 0)
			return -1;
	}
	return arenasync(to);
}

/*
 * The swap's files: beside the index, so a rename keeps them in its
 * directory. For a partition, the new arena's file.
 */
static char*
pname(Arena *a, char *suffix)
{
	return smprint("%s.%s", a->ifile, suffix);
}

static int
rename1(char *from, char *to)
{
	char *base;
	Dir d;

	base = strrchr(to, '/');
	base = base != nil ? base+1 : to;
	nulldir(&d);
	d.name = base;
	return dirwstat(from, &d);
}

static int
exists(char *file)
{
	Dir d;

	return dirstat(file, &d) == 0;
}

/* from in to's place, to removed first if it's there */
static int
replace(char *from, char *to)
{
	if(exists(to) && remove(to) < 0)
		return -1;
	return rename1(from, to);
}

/* file onto the partition fd, from 0, with a zero block's header after it */
static int
copyback(char *file, int fd)
{
	static uchar buf[Blocksize];
	uvlong off;
	long n;
	int f;

	if((f = open(file, OREAD)) < 0)
		return -1;
	for(off = 0; (n = read(f, buf, sizeof buf)) > 0; off += n)
		if(pwrite(fd, buf, n, off) != n){
			close(f);
			return -1;
		}
	close(f);
	if(n < 0)
		return -1;
	memset(buf, 0, Bhdr);
	pwrite(fd, buf, Bhdr, off);	/* not there at all, if it's the partition's end */
	return 0;
}

/*
 * What a prune cut short, finished, for a writer about to open the
 * arena, which is three steps as the arena is opened. pruneresume
 * before: a whole ARENA.prune put in a file arena's place. Then once
 * it's open, for a partition (dev): INDEX.arena copied onto it, and
 * INDEX.prune put in the index's place. pruneadopt once the index
 * hasn't loaded: INDEX.prune put in its place if it's this arena's.
 */
int
pruneresume(char *file)
{
	char *staged;
	int r;

	if((staged = smprint("%s.prune", file)) == nil)
		return -1;
	r = 0;
	if(exists(staged))
		r = replace(staged, file);
	free(staged);
	return r;
}

int
pruneresumedev(Arena *a)
{
	char *staged, *ni;
	int r;

	r = -1;
	staged = pname(a, "arena");
	ni = pname(a, "prune");
	if(staged == nil || ni == nil)
		goto out;
	if(exists(staged)){
		if(copyback(staged, a->fd) < 0)
			goto out;
		if(exists(ni) && replace(ni, a->ifile) < 0)
			goto out;
		if(remove(staged) < 0)
			goto out;
	}
	r = 0;
out:
	free(staged);
	free(ni);
	return r;
}

int
pruneadopt(Arena *a)
{
	char *ni, *keep;
	int r;

	if((ni = pname(a, "prune")) == nil)
		return -1;
	r = -1;
	keep = a->ifile;
	a->ifile = ni;
	if(exists(ni) && indexload(a) == 0){
		a->ifile = keep;
		r = replace(ni, keep);
	}
	a->ifile = keep;
	free(ni);
	return r;
}

/* leftovers of a prune that didn't get as far as the swap */
static void
clean(Arena *a)
{
	char *f;
	int i;
	static char *sfx[] = {"prune", "prune.lock", "prune.new", "arena.new"};

	for(i = 0; i < (int)nelem(sfx); i++)
		if((f = pname(a, sfx[i])) != nil){
			remove(f);
			free(f);
		}
	if(!a->dev && (f = smprint("%s.prune.new", a->file)) != nil){
		remove(f);
		free(f);
	}
}

/*
 * Prune a, which is open for writing, by the policy keep. stop, for
 * tests, ends it where a crash would: 1 when the new arena is whole, 2
 * when it's become the arena and nothing after is done (a partition
 * not yet written, an index not yet replaced).
 */
int
prune(Arena *a, char *keep, int dryrun, int verbose, int stop)
{
	Rule rule[Maxrule];
	Snapr *s;
	Arena *b;
	char *na, *ni, *nl, *staged;
	int nr, n, i, kept, r;
	uvlong blocks;

	b = nil;
	na = ni = nl = staged = nil;
	r = -1;
	n = 0;
	if((nr = parsekeep(keep, rule)) < 0)
		return -1;
	if((s = mallocz((a->nroot+1) * sizeof *s, 1)) == nil)
		return -1;
	for(i = 0; i < a->nroot; i++){
		if((s[n].r = rootload(a, a->roots[i])) == nil){
			fprint(2, "ash: %r: left out\n");
			continue;
		}
		s[n].order = i;
		n++;
	}
	choose(s, n, rule, nr);
	qsort(s, n, sizeof *s, byorder);
	kept = 0;
	for(i = 0; i < n; i++){
		kept += s[i].keep;
		if(!s[i].keep && (verbose || dryrun))
			print("%s %s %s: removed\n", s[i].r->name, s[i].r->source, s[i].r->tree);
	}
	if(dryrun){
		print("%d of %d snapshot%s kept\n", kept, n, n == 1 ? "" : "s");
		r = 0;
		goto out;
	}
	clean(a);
	na = a->dev ? pname(a, "arena.new") : smprint("%s.prune.new", a->file);
	ni = pname(a, "prune");
	nl = pname(a, "prune.lock");
	staged = a->dev ? pname(a, "arena") : smprint("%s.prune", a->file);
	if(na == nil || ni == nil || nl == nil || staged == nil)
		goto out;
	if(arenaformat(na, ni, a->size) < 0 || (b = arenaopen(na, ni, 1)) == nil)
		goto bad;
	if(copyall(a, b, s, n) < 0)
		goto bad;
	blocks = b->nused;
	arenaclose(b);
	b = nil;
	remove(nl);
	if(stop == 1)
		goto done;
	/* the moment it's the arena: from here, what's left undone is pruneresume's */
	if(rename1(na, staged) < 0)
		goto bad;
	if(stop == 2)
		goto done;
	if(a->dev){
		if(pruneresumedev(a) < 0)
			goto out;
	}else if(replace(staged, a->file) < 0 || replace(ni, a->ifile) < 0)
		goto out;
done:
	print("%d of %d snapshot%s kept, %llu of %llu block%s\n", kept, n, n == 1 ? "" : "s",
		blocks, a->nused, a->nused == 1 ? "" : "s");
	r = 0;
	goto out;
bad:
	arenaclose(b);
	b = nil;
	if(na != nil)
		remove(na);
	if(ni != nil)
		remove(ni);
	if(nl != nil)
		remove(nl);
out:
	arenaclose(b);
	for(i = 0; i < n; i++)
		rootfree(s[i].r);
	free(s);
	free(na);
	free(ni);
	free(nl);
	free(staged);
	return r;
}
