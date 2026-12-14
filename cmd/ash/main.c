#include <u.h>
#include <libc.h>
#include "ash.h"

/*
 * ash: the archive of daily snapshots (docs/storage.md, "Ash"; ash(8)).
 *
 *	ash [-a arena] [-i index] format [-s size]
 *	ash [-a arena] [-i index] snap [-v] [-t tree] [-n name]
 *	ash snap -r machine [-h addr] [-k keys] [-v] [-t tree] [-n name]
 *	ash [-a arena] [-i index] serve [-s source] [-m mtpt]
 *	ash [-a arena] [-i index] prune [-nv] [-k policy]
 *	ash [-a arena] [-i index] store
 *	ash [-a arena] [-i index] roots
 *	ash [-a arena] [-i index] check
 *	ash [-a arena] [-i index] index
 *
 * The arena and its index are named by -a and -i, or by /adm/ash's
 * arena and index lines; an index not named is the arena's name with
 * .index after it. prune's policy is -k, or, for /adm/ash's arena, its
 * keep line; all (every snapshot kept) if neither. snap's tree is -t, or
 * for /adm/ash's arena its tree line; / if neither.
 */

static char *arenafile;
static char *indexfile;
static char *keep;
static char *ctree;

static void
usage(void)
{
	fprint(2, "usage: ash [-a arena] [-i index] format [-s size]\n"
		"	ash [-a arena] [-i index] snap [-v] [-t tree] [-n name]\n"
		"	ash snap -r machine [-h addr] [-k keys] [-v] [-t tree] [-n name]\n"
		"	ash [-a arena] [-i index] serve [-s source] [-m mtpt]\n"
		"	ash [-a arena] [-i index] prune [-nv] [-k policy]\n"
		"	ash [-a arena] [-i index] roots | check | index | store\n");
	exits("usage");
}

char*
sysname(void)
{
	char buf[64], *p;
	int fd, n;

	if((fd = open("/dev/sysname", OREAD)) < 0)
		return nil;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if(n < 0)
		return nil;
	buf[n] = 0;
	if((p = strchr(buf, '\n')) != nil)
		*p = 0;
	if(buf[0] == 0)
		strcpy(buf, "torch");
	return strdup(buf);
}

/* /adm/ash's arena, index and keep */
static void
config(void)
{
	char buf[1024], *p, *e, *f[3];
	int fd, n;

	if((fd = open("/adm/ash", OREAD)) < 0)
		sysfatal("no arena: -a, or /adm/ash: %r");
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if(n < 0)
		sysfatal("/adm/ash: %r");
	buf[n] = 0;
	for(p = buf; p != nil && *p != 0; p = e){
		if((e = strchr(p, '\n')) != nil)
			*e++ = 0;
		if(*p == '#')
			continue;
		if(strncmp(p, "keep ", 5) == 0 && keep == nil){
			keep = strdup(p+5);
			continue;
		}
		if(tokenize(p, f, nelem(f)) != 2)
			continue;
		if(strcmp(f[0], "arena") == 0 && arenafile == nil)
			arenafile = strdup(f[1]);
		else if(strcmp(f[0], "index") == 0 && indexfile == nil)
			indexfile = strdup(f[1]);
		else if(strcmp(f[0], "tree") == 0 && ctree == nil)
			ctree = strdup(f[1]);
	}
	if(arenafile == nil)
		sysfatal("/adm/ash: no arena");
}

static uvlong
size(char *s)
{
	uvlong v;
	char *e;

	v = strtol(s, &e, 10);
	switch(*e){
	case 'k':
	case 'K':
		v <<= 10;
		e++;
		break;
	case 'm':
	case 'M':
		v <<= 20;
		e++;
		break;
	case 'g':
	case 'G':
		v <<= 30;
		e++;
		break;
	}
	if(*e != 0 || e == s)
		sysfatal("bad size %s", s);
	return v;
}

/* the arena's and index's names, from /adm/ash if not given */
static void
names(void)
{
	if(arenafile == nil)
		config();
	if(indexfile == nil && (indexfile = smprint("%s.index", arenafile)) == nil)
		sysfatal("%r");
}

static int
access(char *file)
{
	Dir d;

	return dirstat(file, &d) == 0 ? 0 : -1;
}

static Arena*
open1(int write)
{
	Arena *a;

	names();
	if((a = arenaopen(arenafile, indexfile, write)) == nil)
		sysfatal("%r");
	return a;
}

static void
format(int argc, char **argv)
{
	uvlong sz;

	sz = 0;
	ARGBEGIN{
	case 's':
		sz = size(EARGF(usage()));
		break;
	default:
		usage();
	}ARGEND
	if(argc != 0)
		usage();
	names();
	if(arenaformat(arenafile, indexfile, sz) < 0)
		sysfatal("%r");
}

static void
dosnap(int argc, char **argv)
{
	char *tree, *name, path[Maxpath], *remote, *addr, *keys;
	Arena *a;
	int fd, v;

	tree = nil;
	name = nil;
	remote = addr = nil;
	keys = "/n/keys";
	v = 0;
	ARGBEGIN{
	case 'r':
		remote = EARGF(usage());
		break;
	case 'h':
		addr = EARGF(usage());
		break;
	case 'k':
		keys = EARGF(usage());
		break;
	case 't':
		tree = EARGF(usage());
		break;
	case 'n':
		name = EARGF(usage());
		break;
	case 'v':
		v = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc != 0)
		usage();
	if(tree == nil){
		if(remote == nil)
			names();
		tree = ctree != nil ? ctree : "/";
	}
	/* the tree by its whole name, which is where serve shows it */
	if((fd = open(tree, OREAD)) < 0 || fd2path(fd, path, sizeof path) < 0)
		sysfatal("%s: %r", tree);
	close(fd);
	if(remote != nil){
		if(arenafile != nil)
			usage();
		if((a = arenadial(keys, remote, addr)) == nil)
			sysfatal("%r");
	}else
		a = open1(1);
	if(snap(a, path, name, v) < 0)
		sysfatal("%r");
	arenaclose(a);
}

static void
doserve(int argc, char **argv)
{
	char *src, *mtpt;

	src = nil;
	mtpt = "/n/ash";
	ARGBEGIN{
	case 's':
		src = EARGF(usage());
		break;
	case 'm':
		mtpt = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	if(argc != 0)
		usage();
	if(src == nil && (src = sysname()) == nil)
		sysfatal("sysname: %r");
	serve(open1(0), src, mtpt);
}

static void
doprune(int argc, char **argv)
{
	Arena *a;
	char *k;
	int n, v, stop;

	k = nil;
	n = v = stop = 0;
	ARGBEGIN{
	case 'k':
		k = EARGF(usage());
		break;
	case 'n':
		n = 1;
		break;
	case 'v':
		v = 1;
		break;
	case 'x':
		stop = atoi(EARGF(usage()));	/* stop where a crash would: for tests */
		break;
	default:
		usage();
	}ARGEND
	if(argc != 0)
		usage();
	a = open1(1);
	if(k == nil)
		k = keep != nil ? keep : "all";
	if(prune(a, k, n, v, stop) < 0)
		sysfatal("%r");
	arenaclose(a);
}

static void
roots(void)
{
	Arena *a;
	Root *r;
	int i;

	a = open1(0);
	for(i = 0; i < a->nroot; i++){
		if((r = rootload(a, a->roots[i])) == nil){
			fprint(2, "ash: %r\n");
			continue;
		}
		print("%s %s %s: %llu files, %llu read\n", r->name, r->source, r->tree, r->files, r->read);
		rootfree(r);
	}
	arenaclose(a);
}

typedef struct Count Count;
struct Count {
	uvlong	blocks[Troot+1];
	uvlong	files;
	int	bad;
};

static int
countblock(Arena *a, uvlong off, int type, uchar *hash, uchar *data, int n, void *arg)
{
	USED(a);
	USED(off);
	USED(hash);
	USED(data);
	USED(n);
	((Count*)arg)->blocks[type]++;
	return 0;
}

/* every block of e's contents read (and so its hash checked) */
static void
checkent(Arena *a, Ent *e, char *path, Count *c)
{
	static uchar buf[Blocksize];
	char *strs, *p;
	Ent *ents;
	uvlong off;
	long n;
	int i, ne;

	c->files++;
	if(e->d.qid.type & QTDIR){
		if((ents = dirload(a, e, &ne, &strs)) == nil){
			fprint(2, "ash: %s: %r\n", path);
			c->bad++;
			return;
		}
		for(i = 0; i < ne; i++){
			if((p = smprint("%s/%s", path, ents[i].d.name)) == nil)
				sysfatal("%r");
			checkent(a, &ents[i], p, c);
			free(p);
		}
		free(ents);
		free(strs);
		return;
	}
	for(off = 0; off < (uvlong)e->d.length; off += n)
		if((n = sread(a, Tdata, e->hash, e->d.length, buf, sizeof buf, off)) <= 0){
			fprint(2, "ash: %s: %r\n", path);
			c->bad++;
			return;
		}
}

static void
check(void)
{
	Count c;
	Arena *a;
	Root *r;
	vlong end;
	uvlong n;
	int i;

	a = open1(0);
	memset(&c, 0, sizeof c);
	if((end = arenascan(a, Arenahdr, countblock, &c)) < 0)
		sysfatal("%r");
	if((uvlong)end < a->end){
		fprint(2, "ash: the arena ends at %llu, the index says %llu\n", end, a->end);
		c.bad++;
	}
	for(i = 0; i < a->nroot; i++){
		if((r = rootload(a, a->roots[i])) == nil){
			fprint(2, "ash: %r\n");
			c.bad++;
			continue;
		}
		checkent(a, &r->top, r->name, &c);
		rootfree(r);
	}
	n = c.blocks[Tdata] + c.blocks[Tpointer] + c.blocks[Tdir] + c.blocks[Troot];
	print("%llu block%s: %llu data, %llu pointer, %llu directory, %llu root; %d snapshots, %llu files\n",
		n, n == 1 ? "" : "s", c.blocks[Tdata], c.blocks[Tpointer], c.blocks[Tdir], c.blocks[Troot], a->nroot, c.files);
	arenaclose(a);
	if(c.bad)
		exits("bad");
}

static void
reindex(void)
{
	Arena *a;

	a = open1(1);
	if(indexrebuild(a) < 0)
		sysfatal("%r");
	print("%llu block%s, %d snapshot%s\n", a->nused, a->nused == 1 ? "" : "s", a->nroot, a->nroot == 1 ? "" : "s");
	arenaclose(a);
}

void
main(int argc, char **argv)
{
	char *cmd;

	ARGBEGIN{
	case 'a':
		arenafile = EARGF(usage());
		break;
	case 'i':
		indexfile = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	if(argc < 1)
		usage();
	cmd = argv[0];
	if(strcmp(cmd, "format") == 0)
		format(argc, argv);
	else if(strcmp(cmd, "snap") == 0)
		dosnap(argc, argv);
	else if(strcmp(cmd, "serve") == 0)
		doserve(argc, argv);
	else if(strcmp(cmd, "prune") == 0)
		doprune(argc, argv);
	else if(strcmp(cmd, "roots") == 0 && argc == 1)
		roots();
	else if(strcmp(cmd, "check") == 0 && argc == 1)
		check();
	else if(strcmp(cmd, "index") == 0 && argc == 1)
		reindex();
	else if(strcmp(cmd, "store") == 0 && argc == 1){
		/* with no arena, store says so to the caller */
		if(arenafile != nil || access("/adm/ash") == 0)
			names();
		store(arenafile, indexfile);
	}
	else
		usage();
	exits(nil);
}
