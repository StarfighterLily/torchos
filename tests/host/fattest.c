/*
 * fattest: libfat on the host (docs/build.md, "Host unit tests"), built
 * with ASan and UBSan where the host has them.
 *
 *	fattest seed steps prefix
 *
 * For each type of FAT, a volume in memory: random operations against a model of what it
 * should hold, the whole tree compared after each remount, then with
 * reads and writes that fail; the volume as it ends is left in prefix.TYPE.img
 * and what the model has in prefix.TYPE.lst, for tools/fatck.py to compare. Then the writes
 * of more operations are logged: the volume before them is left in prefix.TYPE.base
 * and they in prefix.TYPE.log (each its place, length and bytes; a flush
 * has place -1 and none), for
 * hosttest.py to check the volume as the first K of them left it. Then damage: random bytes of the FAT,
 * directories and boot sector changed, and everything read and changed
 * that can be, which must only fail cleanly. Exits 1 at the first difference.
 */
#include <u.h>
#include <libc.h>
#include <fat.h>

enum {
	Nnode	= 160,
	Nopen	= 6,
	Maxfile	= 300*1024,
	Maxlog	= 20000,
	Ncrashop = 300,
};

typedef struct Node Node;
struct Node {
	int	used;
	int	isdir;
	int	parent;
	int	rdonly;
	char	name[64];
	uchar	*data;
	u32	len;
	u32	cap;
};

typedef struct Open Open;
struct Open {
	Fnode	*f;
	int	n;		/* the model's, -1 if it has been removed */
	uchar	*data;		/* then this is what it holds */
	u32	len;
};

typedef struct Log Log;
struct Log {
	vlong	off;
	long	n;
	uchar	*data;
};

static Node	node[Nnode];
static Open	opened[Nopen];
static Fat	fat;
static uchar	*mem;
static vlong	memlen;
static u64	rng;
static u64	seed;
static long	step;
static int	type;
static char	*phase = "start";
static int	rfault, wfault;		/* one in so many transfers fails */
static int	nfault;
static int	logging;
static Log	logs[Maxlog];
static int	nlog;
static u32	clockv = 1767225600;
static int	namekind;		/* how odd names are */

static u64
rnd(u64 n)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return n ? rng % n : 0;
}

static char*
why(void)
{
	static char buf[ERRMAX];

	errstr(buf, sizeof buf);
	return buf;
}

static noreturn void
fail(char *fmt, ...)
{
	va_list a;

	printf("fattest: seed %llu, FAT%d, %s, step %ld: ", seed, type, phase, step);
	va_start(a, fmt);
	vprintf(fmt, a);
	va_end(a);
	printf("\n");
	fflush(stdout);
	exit(1);
}

static int
memio(Fat *f, int write, void *buf, long n, vlong off)
{
	USED(f);
	if(n < 0 || off < 0 || off + n > memlen){
		werrstr("i/o error: past the end");
		return -1;
	}
	if((write ? wfault : rfault) != 0 && rnd(write ? wfault : rfault) == 0){
		nfault++;
		werrstr("i/o error: injected");
		return -1;
	}
	if(!write){
		memmove(buf, mem + off, n);
		return 0;
	}
	if(logging && nlog < Maxlog){
		logs[nlog].off = off;
		logs[nlog].n = n;
		logs[nlog].data = malloc(n);
		memmove(logs[nlog].data, buf, n);
		nlog++;
	}
	memmove(mem + off, buf, n);
	return 0;
}

/* in the log, a place of -1: what came before is on the disk before what comes after */
static int
memflush(Fat *f)
{
	USED(f);
	if(logging && nlog < Maxlog){
		logs[nlog].off = -1;
		logs[nlog].n = 0;
		logs[nlog].data = nil;
		nlog++;
	}
	return 0;
}

static u32
now(void)
{
	clockv += 2;
	return clockv;
}

static void
setup(void)
{
	memset(&fat, 0, sizeof fat);
	fat.io = memio;
	fat.flush = memflush;
	fat.now = now;
	fat.length = memlen;
}

static void
mount(void)
{
	setup();
	if(fatopen(&fat) < 0)
		fail("fatopen: %s", why());
	if(fat.type != type)
		fail("it's FAT%d", fat.type);
	if(fat.wasdirty)
		fail("not clean");
}

/* every open file given up: what the model has of them too */
static void
closeall(void)
{
	int i;

	for(i = 0; i < Nopen; i++)
		if(opened[i].f != nil){
			fatput(&fat, opened[i].f);
			free(opened[i].data);
			memset(&opened[i], 0, sizeof opened[i]);
		}
}

static void
unmount(void)
{
	closeall();
	if(fatsync(&fat) < 0)
		fail("fatsync: %s", why());
	if(fat.ngone != 0)
		fail("%d removed files still in use", fat.ngone);
	if(fat.marked)
		fail("still marked");
	if(type == 32 && fat.nfree == ~0U)
		fail("the count of free clusters was lost");
	if(fatchecknode(&fat) < 0)
		fail("nodes still in use");
	fatclose(&fat);
}

/* the model */

static Fnode*
walkto(int n)
{
	Fnode *d, *f;

	if(n == 0)
		return fatref(fat.root);
	if((d = walkto(node[n].parent)) == nil)
		return nil;
	f = fatwalk(&fat, d, node[n].name);
	fatput(&fat, d);
	return f;
}

static int
same(char *a, char *b)
{
	for(; *a != 0 && *b != 0; a++, b++)
		if((*a >= 'a' && *a <= 'z' ? *a - 0x20 : *a) != (*b >= 'a' && *b <= 'z' ? *b - 0x20 : *b))
			return 0;
	return *a == *b;
}

static int
lookup(int dir, char *name)
{
	int i;

	for(i = 1; i < Nnode; i++)
		if(node[i].used && node[i].parent == dir && same(node[i].name, name))
			return i;
	return -1;
}

static int
pick(int wantdir)
{
	int i, k;

	for(k = 0; k < 40; k++){
		i = rnd(Nnode);
		if(node[i].used && (wantdir < 0 || node[i].isdir == wantdir))
			return i;
	}
	return -1;
}

static int
haschild(int d)
{
	int i;

	for(i = 1; i < Nnode; i++)
		if(node[i].used && node[i].parent == d)
			return 1;
	return 0;
}

/* names of every kind: 8.3, small letters, long, alike but for the number, not ASCII, astral */
static void
newname(char *s)
{
	static char *kinds[] = {"F%03d.TXT", "f%03d.c", "a longer name %03d.text", "LONGFILENAME%d.TXT", "sm\xc3\xb8rrebr\xc3\xb8 %d",
		"%d.tar.gz", ".profile%d", "\xe6\x97\xa5\xe6\x9c\xac%d", "\xf0\x9f\x94\xa5%d", "x+y=%d[1].h", "thirteenchr%02d", "NOEXT%d",
		"twenty-six characters in%02d", "Mixed%d.Txt"};

	sprintf(s, kinds[rnd(namekind ? nelem(kinds) : 3)], (int)rnd(90));
}

static uchar*
pattern(u32 len)
{
	uchar *p;
	u32 i, x;

	p = malloc(len + 1);
	x = rnd(1<<30);
	for(i = 0; i < len; i++)
		p[i] = (x + i*7) ^ i>>8;
	return p;
}

static void
setlen(Node *n, u32 len)
{
	if(len > n->cap){
		n->cap = len*2;
		n->data = realloc(n->data, n->cap);
	}
	if(len > n->len)
		memset(n->data + n->len, 0, len - n->len);
	n->len = len;
}

static int
full(void)
{
	char *s;

	s = why();
	return strcmp(s, "file system full") == 0 || strcmp(s, "directory full") == 0;
}

static void
compare(Fnode *f, uchar *data, u32 len, char *name)
{
	static uchar buf[Maxfile + 100];
	long n, k;

	if(f->size != len)
		fail("%s: length %u, not %u", name, f->size, len);
	for(n = 0; ; n += k){
		k = 1 + rnd(20000);
		if((k = fatread(&fat, f, buf + n, n + k > Maxfile+99 ? Maxfile+99 - n : k, n)) < 0)
			fail("%s: read: %s", name, why());
		if(k == 0)
			break;
	}
	if(n != (long)len || (len != 0 && memcmp(buf, data, len) != 0))
		fail("%s: not what was written", name);
}

static void
comparedir(int d)
{
	Fnode *dir, *f;
	Fent e;
	u64 path;
	u32 idx, vers;
	int i, n, r;

	if((dir = walkto(d)) == nil)
		fail("%s: %s", node[d].name, why());
	n = 0;
	idx = 0;
	while((r = fatdirread(&fat, dir, &idx, &e, &path, &vers)) == 1){
		if((i = lookup(d, e.name)) < 0)
			fail("%s/%s: shouldn't be there", node[d].name, e.name);
		if(((e.attr & Adir) != 0) != node[i].isdir || ((e.attr & Ardonly) != 0) != node[i].rdonly)
			fail("%s/%s: attributes %x", node[d].name, e.name, e.attr);
		if((f = fatwalk(&fat, dir, e.name)) == nil)
			fail("%s: %s", e.name, why());
		if(f->path != path || f->vers != vers || f->isdir != node[i].isdir)
			fail("%s: another qid when walked to", e.name);
		if(!f->isdir)
			compare(f, node[i].data, node[i].len, e.name);
		fatput(&fat, f);
		/* the 8.3 name finds it too */
		if((f = fatwalk(&fat, dir, e.shortname)) == nil || f->path != path)
			fail("%s: not found as %s", e.name, e.shortname);
		fatput(&fat, f);
		n++;
	}
	if(r < 0)
		fail("%s: reading it: %s", node[d].name, why());
	for(i = 1; i < Nnode; i++)
		if(node[i].used && node[i].parent == d){
			n--;
			if(node[i].isdir)
				comparedir(i);
		}
	if(n != 0)
		fail("%s: %d files missing", node[d].name, -n);
	fatput(&fat, dir);
}

/* how the operation went against how it should have: 1 if it was done */
static int
went(int ok, int should, char *what, char *name)
{
	if(ok && !should)
		fail("%s %s: should have failed", what, name);
	if(!ok && should && !full())
		fail("%s %s: %s", what, name, why());
	return ok;
}

static void
freenode(int i)
{
	int k;

	/* what's open keeps what it holds */
	for(k = 0; k < Nopen; k++)
		if(opened[k].f != nil && opened[k].n == i){
			opened[k].n = -1;
			opened[k].len = node[i].len;
			opened[k].data = malloc(node[i].len + 1);
			memmove(opened[k].data, node[i].data, node[i].len);
		}
	free(node[i].data);
	memset(&node[i], 0, sizeof node[i]);
}

static Fnode*
must(int n)
{
	Fnode *f;

	if((f = walkto(n)) == nil)
		fail("%s: %s", node[n].name, why());
	return f;
}

static void
op(void)
{
	Fnode *f, *d;
	Node *n;
	uchar *p;
	char name[80];
	int i, k, slot, dir, isdir, rdonly;
	u32 off, len;

	switch(rnd(20)){
	case 0: case 1: case 2: case 3:
		if((dir = pick(1)) < 0)
			return;
		newname(name);
		for(slot = 1; slot < Nnode && node[slot].used; slot++)
			;
		if(slot == Nnode)
			return;
		isdir = rnd(4) == 0;
		rdonly = !isdir && rnd(10) == 0;
		d = must(dir);
		f = fatcreate(&fat, d, name, isdir, rdonly);
		fatput(&fat, d);
		if(!went(f != nil, lookup(dir, name) < 0, "create", name))
			return;
		n = &node[slot];
		n->used = 1;
		n->isdir = isdir;
		n->rdonly = rdonly;
		n->parent = dir;
		strcpy(n->name, name);
		fatput(&fat, f);
		return;
	case 4: case 5: case 6: case 7: case 8: case 9:
		if((i = pick(0)) < 0)
			return;
		n = &node[i];
		f = must(i);
		off = rnd(3) ? n->len : rnd(n->len + 1 + (rnd(8) == 0 ? 60000 : 0));
		len = 1 + rnd(rnd(4) ? 3000 : 40000);
		if(off + len < Maxfile){
			p = pattern(len);
			k = fatwrite(&fat, f, p, len, off);
			if(went(k == (int)len, 1, "write", n->name)){
				if(off + len > n->len)
					setlen(n, off + len);
				memmove(n->data + off, p, len);
			}
			free(p);
		}
		if(rnd(3) == 0 && fatsync(&fat) < 0)
			fail("fatsync: %s", why());
		fatput(&fat, f);
		return;
	case 10: case 11:
		if((i = pick(0)) < 0)
			return;
		f = must(i);
		len = rnd(3) ? rnd(node[i].len + 1) : rnd(50000);
		if(rnd(3) == 0)
			len = 0;
		if(went(fatresize(&fat, f, len) == 0, 1, "resize", node[i].name))
			setlen(&node[i], len);
		fatput(&fat, f);
		return;
	case 12: case 13: case 14:
		if((i = pick(-1)) < 0)
			return;
		f = must(i);
		if(went(fatremove(&fat, f) == 0, i != 0 && !(node[i].isdir && haschild(i)), "remove", node[i].name))
			freenode(i);
		fatput(&fat, f);
		return;
	case 15: case 16:
		if((i = pick(-1)) < 0)
			return;
		newname(name);
		if(rnd(6) == 0 && i != 0){	/* the same, in other letters */
			strcpy(name, node[i].name);
			for(k = 0; name[k] != 0; k++)
				if(name[k] >= 'a' && name[k] <= 'z')
					name[k] -= 'a'-'A';
		}
		f = must(i);
		k = lookup(node[i].parent, name);
		if(went(fatrename(&fat, f, name) == 0, i != 0 && (k < 0 || k == i), "rename", name))
			strcpy(node[i].name, name);
		fatput(&fat, f);
		return;
	case 17:
		if((i = pick(0)) < 0)
			return;
		f = must(i);
		rdonly = rnd(2);
		if(went(fatsetrdonly(&fat, f, rdonly) == 0 && fatsettime(&fat, f, now()) == 0, 1, "chmod", node[i].name))
			node[i].rdonly = rdonly;
		fatput(&fat, f);
		return;
	case 18:
		/* open one, or look at one open and close it */
		k = rnd(Nopen);
		if(opened[k].f != nil){
			f = opened[k].f;
			i = opened[k].n;
			if(i >= 0)
				compare(f, node[i].data, node[i].len, node[i].name);
			else{
				compare(f, opened[k].data, opened[k].len, "a removed file");
				if(f->ref == 1 && fatwrite(&fat, f, "written", 7, 0) < 0 && !full())
					fail("write to a removed file: %s", why());
			}
			fatput(&fat, f);
			free(opened[k].data);
			memset(&opened[k], 0, sizeof opened[k]);
			return;
		}
		if((i = pick(0)) < 0)
			return;
		opened[k].f = must(i);
		opened[k].n = i;
		return;
	case 19:
		if((i = pick(0)) < 0)
			return;
		f = must(i);
		compare(f, node[i].data, node[i].len, node[i].name);
		fatput(&fat, f);
		return;
	}
}

/* the model, as fatck.py lists it */
static void
listing(FILE *o, int d, char *path)
{
	char sub[2000];
	u32 crc, i, k;
	int n;

	for(n = 1; n < Nnode; n++){
		if(!node[n].used || node[n].parent != d)
			continue;
		snprintf(sub, sizeof sub, "%s/%s", path, node[n].name);
		if(node[n].isdir){
			fprintf(o, "%s /\n", sub);
			listing(o, n, sub);
			continue;
		}
		crc = ~0U;
		for(i = 0; i < node[n].len; i++){
			crc ^= node[n].data[i];
			for(k = 0; k < 8; k++)
				crc = crc&1 ? crc>>1 ^ 0xEDB88320 : crc>>1;
		}
		fprintf(o, "%s %u %08x\n", sub, node[n].len, ~crc);
	}
}

static void
dump(char *prefix, char *what)
{
	char name[1000];
	FILE *o;

	snprintf(name, sizeof name, "%s.%d.%s", prefix, type, what);
	if((o = fopen(name, "wb")) == NULL || fwrite(mem, 1, memlen, o) != (size_t)memlen || fclose(o) != 0)
		fail("%s: can't write it", name);
}

static void
clearmodel(void)
{
	int i;

	for(i = 0; i < Nnode; i++){
		free(node[i].data);
		memset(&node[i], 0, sizeof node[i]);
	}
	node[0].used = node[0].isdir = 1;
	strcpy(node[0].name, "(root)");
}

static void
format(int t, vlong size, int clussec)
{
	Ffmt m;
	uchar *p;
	vlong i;

	type = t;
	free(mem);
	memlen = size;
	mem = malloc(size);
	for(i = 0; i < size; i++)
		mem[i] = i*13 + (i>>9);	/* what was on the disk before */
	memset(&m, 0, sizeof m);
	m.type = t;
	m.clussec = clussec;
	m.serial = rnd(1<<30);
	if(rnd(2))
		strcpy(m.label, "FAT TEST");
	setup();
	if(fatformat(&fat, size, &m) < 0)
		fail("fatformat: %s", why());
	/* past the entry that says the rest are free, what look like files */
	p = mem + (vlong)(t == 32 ? fat.datasec : fat.rootsec)*512;
	for(i = 2; i < 16; i++){
		memmove(p + i*32, "GARBAGE TXT", 11);
		p[i*32 + 7] = 'A' + i;
		p[i*32 + 26] = 3;
	}
	clearmodel();
}

/* reads and writes that fail: the model is of no more use, but nothing may break */
static void
faults(void)
{
	Fnode *f, *d;
	char name[80];
	uchar *p;
	int i, k;

	phase = "faults";
	mount();
	for(i = 0; i < 400; i++, step++){
		rfault = rnd(2) ? 60 : 0;
		wfault = rnd(2) ? 40 : 0;
		if(fat.bad){
			rfault = wfault = 0;
			fatclose(&fat);
			setup();
			if(fatopen(&fat) < 0)
				fail("fatopen: %s", why());
			continue;
		}
		newname(name);
		if((f = fatwalk(&fat, fat.root, name)) == nil && (f = fatcreate(&fat, fat.root, name, rnd(5) == 0, 0)) == nil)
			continue;
		switch(rnd(5)){
		case 0:
			fatremove(&fat, f);
			break;
		case 1:
			newname(name);
			fatrename(&fat, f, name);
			break;
		case 2:
			fatresize(&fat, f, rnd(20000));
			break;
		case 3:
			if(f->isdir){
				if((d = fatcreate(&fat, f, name, 0, 0)) != nil)
					fatput(&fat, d);
				break;
			}
			/* fall through */
		default:
			k = rnd(20000);
			p = pattern(k);
			fatwrite(&fat, f, p, k, rnd(30000));
			fatread(&fat, f, p, k, 0);
			free(p);
			break;
		}
		fatput(&fat, f);
	}
	rfault = wfault = 0;
	if(nfault == 0)
		fail("none");
	fatclose(&fat);
}

static void
crashes(char *prefix)
{
	char name[1000];
	FILE *o;
	int i;

	phase = "crash";
	dump(prefix, "base");
	mount();
	logging = 1;
	for(i = 0; i < Ncrashop; i++, step++)
		op();
	logging = 0;
	unmount();
	if(nlog == Maxlog)
		fail("too many writes");
	snprintf(name, sizeof name, "%s.%d.log", prefix, type);
	if((o = fopen(name, "wb")) == NULL)
		fail("%s: can't write it", name);
	for(i = 0; i < nlog; i++){
		fwrite(&logs[i].off, 8, 1, o);
		fwrite(&logs[i].n, 4, 1, o);
		fwrite(logs[i].data, 1, logs[i].n, o);
		free(logs[i].data);
	}
	fclose(o);
	nlog = 0;
}

static void
prowl(Fnode *d, int depth, long *left)
{
	static uchar buf[5000];
	Fnode *f;
	Fent e;
	u64 path;
	u32 idx, vers;
	char name[80];

	idx = 0;
	while(--*left > 0 && fatdirread(&fat, d, &idx, &e, &path, &vers) == 1){
		if((f = fatwalk(&fat, d, e.name)) == nil)
			continue;
		if(f->isdir && depth < 20)
			prowl(f, depth+1, left);
		if(!f->isdir){
			fatread(&fat, f, buf, sizeof buf, 0);
			fatread(&fat, f, buf, sizeof buf, f->size/2);
			switch(rnd(6)){
			case 0:
				fatwrite(&fat, f, buf, sizeof buf, f->size > 100000 ? 0 : f->size);
				break;
			case 1:
				fatresize(&fat, f, rnd(2000));
				break;
			case 2:
				newname(name);
				fatrename(&fat, f, name);
				break;
			case 3:
				fatremove(&fat, f);
				break;
			}
		}
		fatput(&fat, f);
	}
	newname(name);
	if((f = fatcreate(&fat, d, name, rnd(3) == 0, 0)) != nil)
		fatput(&fat, f);
}

/* a directory whose entry says it's its own parent: refused, and then every change is */
static void
loop(void)
{
	Fnode *a, *b;
	uchar *good;
	vlong i;
	u32 c;

	phase = "loop";
	good = malloc(memlen);
	memmove(good, mem, memlen);
	mount();
	if((a = fatcreate(&fat, fat.root, "LOOP1", 1, 0)) == nil || (b = fatcreate(&fat, a, "LOOP2", 1, 0)) == nil){
		if(!full())
			fail("making one: %s", why());
		fatclose(&fat);		/* leaving a, if it was made: this volume is done with */
		memmove(mem, good, memlen);
		free(good);
		return;
	}
	c = a->clus;
	fatput(&fat, b);
	fatput(&fat, a);
	unmount();
	for(i = 0; i < memlen && memcmp(mem+i, "LOOP2      ", 11) != 0; i += 32)
		;
	PUT16(mem+i+26, c);
	PUT16(mem+i+20, c>>16);
	mount();
	if((a = fatwalk(&fat, fat.root, "LOOP1")) == nil)
		fail("%s", why());
	if(fatwalk(&fat, a, "LOOP2") != nil || strncmp(why(), "file system damaged", 19) != 0)
		fail("walked into it");
	if(fatcreate(&fat, fat.root, "AFTER", 0, 0) != nil)
		fail("changed after the damage");
	fatput(&fat, a);
	fatclose(&fat);
	memmove(mem, good, memlen);
	free(good);
}

/* a qid's path is one file's: not the next in its place, after a rename or a remove */
static void
qids(void)
{
	Fnode *a, *b, *c;

	phase = "qids";
	mount();
	if((a = fatcreate(&fat, fat.root, "QIDA", 0, 0)) == nil)
		fail("%s", why());
	if(fatrename(&fat, a, "a longer name for the first") < 0 || (b = fatcreate(&fat, fat.root, "QIDB", 0, 0)) == nil)
		fail("%s", why());
	if(a->path == b->path)
		fail("the same for one renamed");
	if(fatremove(&fat, b) < 0 || (c = fatcreate(&fat, fat.root, "QIDC", 0, 0)) == nil)
		fail("%s", why());
	if(c->path == b->path || c->path == a->path)
		fail("the same for one removed");
	fatput(&fat, b);
	fatput(&fat, a);
	fatput(&fat, c);
	unmount();
}

/* a file being renamed is there under one name or the other, whole, after each write of it */
static void
renames(void)
{
	Fnode *f;
	uchar *was, *end, buf[8];
	char from[64], to[64];
	int i, k, n;

	phase = "renames";
	was = malloc(memlen);
	end = malloc(memlen);
	for(i = 0; i < 40; i++, step++){
		sprintf(from, "a file with a name %d", i);
		sprintf(to, i%2 ? "n%d" : "another name, longer than the first one was, %d", i);
		mount();
		if((f = fatcreate(&fat, fat.root, from, 0, 0)) == nil || fatwrite(&fat, f, "whole", 5, 0) != 5 || fatsync(&fat) < 0)
			fail("%s", why());
		memmove(was, mem, memlen);
		logging = 1;
		if(fatrename(&fat, f, to) < 0)
			fail("%s", why());
		logging = 0;
		fatput(&fat, f);
		unmount();
		memmove(end, mem, memlen);
		memmove(mem, was, memlen);
		for(k = 0; k < nlog; k++){
			if(logs[k].off < 0)
				continue;
			memmove(mem + logs[k].off, logs[k].data, logs[k].n);
			free(logs[k].data);
			setup();
			if(fatopen(&fat) < 0)
				fail("%s", why());
			if((f = fatwalk(&fat, fat.root, to)) == nil && (f = fatwalk(&fat, fat.root, from)) == nil)
				fail("%s: gone after write %d", from, k+1);
			n = fatread(&fat, f, buf, sizeof buf, 0);
			if(n != 5 || memcmp(buf, "whole", 5) != 0)
				fail("%s: not what it held, after write %d", from, k+1);
			fatput(&fat, f);
			fatclose(&fat);
		}
		nlog = 0;
		memmove(mem, end, memlen);
	}
	free(was);
	free(end);
}

/* a FAT damaged in a few bytes of what isn't data, many times over */
static void
damage(int rounds)
{
	vlong meta;
	long left;
	int i, k, n;
	uchar *good;

	phase = "damage";
	good = malloc(memlen);
	memmove(good, mem, memlen);
	mount();
	meta = (vlong)fat.datasec * 512;
	fatclose(&fat);
	for(i = 0; i < rounds; i++, step++){
		memmove(mem, good, memlen);
		n = 1 + rnd(20);
		for(k = 0; k < n; k++)
			switch(rnd(4)){
			case 0:
				mem[rnd(i%3 ? 90 : 1) + 11] = rnd(256);
				break;
			case 1:
				mem[rnd(meta)] = rnd(256);
				break;
			case 2:
				mem[meta + rnd(memlen-meta > 200*512 ? 200*512 : memlen-meta)] = rnd(256);
				break;
			case 3:
				/* a cluster number where one may be: chains into chains */
				mem[512*rnd(8) + rnd(512)] = rnd(40);
				break;
			}
		setup();
		if(fatopen(&fat) < 0)
			continue;
		left = 3000;
		prowl(fat.root, 0, &left);
		fatsync(&fat);
		if(fatchecknode(&fat) < 0)
			fail("nodes still in use");
		fatclose(&fat);
	}
	memmove(mem, good, memlen);
	free(good);
}

int
main(int argc, char **argv)
{
	static struct {
		int	type;
		int	kb;
		int	clussec;
	} vols[] = {
		{12, 720, 0}, {12, 2048, 8}, {16, 3000, 1}, {16, 9000, 0}, {32, 34000, 1},
	};
	char name[1000], *prefix;
	long steps, i;
	uint v;
	FILE *o;

	if(argc != 4)
		fail("usage: fattest seed steps prefix");
	seed = strtoull(argv[1], nil, 0);
	steps = strtol(argv[2], nil, 0);
	prefix = argv[3];
	for(v = 0; v < nelem(vols); v++){
		/* one seed, one size of each type */
		if(v == seed%2 || v == 2 + seed%2 || v == 4){
			rng = seed*0x9E3779B97F4A7C15ULL + v + 1;
			step = 0;
			phase = "model";
			namekind = rnd(4) != 0;
			format(vols[v].type, (vlong)vols[v].kb*1024, vols[v].clussec);
			mount();
			comparedir(0);
			for(i = 0; i < steps; i++, step++){
				op();
				if(fat.bad)
					fail("damaged: %s", why());
				if(i%400 == 399){
					comparedir(0);
					unmount();
					mount();
					comparedir(0);
				}
			}
			unmount();
			dump(prefix, "img");
			snprintf(name, sizeof name, "%s.%d.lst", prefix, type);
			if((o = fopen(name, "wb")) == NULL)
				fail("%s: can't write it", name);
			listing(o, 0, "");
			fclose(o);
			crashes(prefix);
			loop();
			damage(type == 32 ? 40 : 400);
			faults();
		}
	}
	format(16, 5000*1024, 1);
	qids();
	renames();
	printf("seed %llu: %ld steps each of FAT12, 16, 32; %d faults\n", seed, steps, nfault);
	return 0;
}
