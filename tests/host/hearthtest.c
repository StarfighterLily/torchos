/*
 * hearthtest: Hearth's shared code on the host (docs/build.md, "Host
 * unit tests"), built with ASan and UBSan where the host has them.
 *
 *	hearthtest [seed [steps]]
 *
 * Random operations on a file system in memory, against a model of what
 * it should hold, with hearthck after every batch and the whole tree
 * compared after each remount; then I/O errors injected (every error
 * path must give back its blocks and leave nothing on the disk), a
 * damaged block (found, not trusted), a fragmented disk (files of many
 * extents, spilling into extent blocks), the name table past a block,
 * and running out of space and inodes' room; large directories, found
 * in by their index; files removed while open when the machine stops;
 * damage of every kind, mended by hearthck -f; then crashes, at points
 * through the writes of rounds of operations (the one under way torn),
 * each replayed and compared. Exits 1 at the first difference, saying
 * the seed and step to run again.
 */
#include "hearthsys.h"
#include "hearth.h"

enum {
	Nnode	= 300,
	Maxwrite = 40000,
};

typedef struct Node Node;
struct Node {
	int	used;
	int	isdir;
	int	parent;
	char	name[16];
	uchar	*data;
	u64	len;
	u64	ino;
	u64	id;		/* never used again, unlike ino and the slot */
};

static Node	node[Nnode];
static Hfs	*fs;
static Bdev	*dev;
static uchar	*mem;
static u64	nblock;
static u64	rng;
static u64	seed;
static long	step;
static char	err[ERRMAX];
static uchar	buf[Maxwrite + Hbsize];
static int	nfaults, faultrate;
static int	anyerror;	/* while faults are injected */
static int	writefaults;	/* and writes fail too */
static int	baselab;	/* error labels outside the operation */
static char	*phase = "start";
static u64	nextid = 1;
static int	crashing;	/* the crash phase: small files, versions kept */
static void	keepver(int f);

static u64
rnd(u64 n)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return n ? rng % n : 0;
}

static noreturn void
fail(char *fmt, ...)
{
	va_list a;

	printf("hearthtest: seed %llu, %s, step %ld: ", seed, phase, step);
	va_start(a, fmt);
	vprintf(fmt, a);
	va_end(a);
	printf("\n");
	exit(1);
}

/* after every operation: nothing held, every waserror popped */
static void
clean(char *what)
{
	if(dev->held != 0)
		fail("%s: %d blocks still held", what, dev->held);
	if(hnerrlab != baselab)
		fail("%s: %d error labels left", what, hnerrlab - baselab);
}

static void
check(char *when)
{
	int n;

	n = hcheck(dev, 0);
	if(n != 0)
		fail("hearthck after %s: %d problems", when, n);
}

static Hinode*
get(int i)
{
	return higet(fs, node[i].ino);
}

static int
find(int parent, char *name)
{
	int i;

	for(i = 0; i < Nnode; i++)
		if(node[i].used && node[i].parent == parent && i != parent && strcmp(node[i].name, name) == 0)
			return i;
	return -1;
}

static int
pick(int dirs, int files)
{
	int i, tries;

	for(tries = 0; tries < 1000; tries++){
		i = rnd(Nnode);
		if(node[i].used && ((node[i].isdir && dirs) || (!node[i].isdir && files)))
			return i;
	}
	return -1;
}

static int
haskids(int d)
{
	int i;

	for(i = 0; i < Nnode; i++)
		if(i != d && node[i].used && node[i].parent == d)
			return 1;
	return 0;
}

/* An error is one of these, or the test fails. */
static void
expect(char *what, char *e1, char *e2)
{
	if(anyerror)
		return;
	if((e1 != nil && strcmp(err, e1) == 0) || (e2 != nil && strcmp(err, e2) == 0))
		return;
	fail("%s: error '%s', expected '%s'", what, err, e1 ? e1 : "none");
}

static void
opcreate(void)
{
	Hinode *dp, *ip;
	char name[16];
	int d, i, isdir, exists;

	d = pick(1, 0);
	for(i = 0; i < Nnode && node[i].used; i++)
		;
	if(d < 0 || i == Nnode)
		return;
	snprint(name, sizeof name, "%c%llu", "fd"[isdir = rnd(4) == 0], rnd(40));
	exists = find(d, name) >= 0;
	dp = get(d);
	if(waserror()){
		strcpy(err, herrstr());
		hiput(fs, dp);
		clean("create");
		expect("create", exists ? Eexist : Efull, nil);
		return;
	}
	ip = hcreate(fs, dp, name, (isdir ? DMDIR : 0) | 0644, 0);
	poperror();
	if(exists)
		fail("create %s: made twice", name);
	node[i].used = 1;
	node[i].isdir = isdir;
	node[i].parent = d;
	strcpy(node[i].name, name);
	node[i].ino = ip->d.ino;
	node[i].id = nextid++;
	node[i].len = 0;
	node[i].data = nil;
	hiput(fs, ip);
	hiput(fs, dp);
	clean("create");
}

static void
modelextend(Node *n, u64 len)
{
	uchar *d;

	if(len <= n->len)
		return;
	d = realloc(n->data, len);
	if(d == nil)
		fail("no memory");
	memset(d + n->len, 0, len - n->len);
	n->data = d;
	n->len = len;
}

/* a write of nothing changes nothing, even past the end */
static void
modelwrite(Node *n, uchar *p, u64 len, u64 off)
{
	if(len == 0)
		return;
	modelextend(n, off + len);
	memmove(n->data + off, p, len);
}

static void
opwrite(void)
{
	Hinode *ip;
	u64 off, len, i;
	int f;
	long r;

	f = pick(0, 1);
	if(f < 0)
		return;
	switch(rnd(4)){
	case 0: len = rnd(200); break;		/* inline, or a little */
	case 1: len = rnd(Hbsize*2); break;
	default: len = rnd(crashing ? 3*Hbsize : Maxwrite); break;
	}
	off = rnd(4) == 0 ? rnd(node[f].len + 1) : rnd(4) == 0 ? node[f].len + rnd(20000) : node[f].len;
	for(i = 0; i < len; i++)
		buf[i] = rnd(256);
	ip = get(f);
	if(waserror()){
		strcpy(err, herrstr());
		hiput(fs, ip);
		clean("write");
		expect("write", Efull, nil);
		return;
	}
	r = hwrite(fs, ip, buf, len, off);
	poperror();
	if((u64)r != len)
		fail("write: %ld of %llu", r, len);
	modelwrite(&node[f], buf, len, off);
	if(ip->d.length != node[f].len)
		fail("write: length %llu, should be %llu", ip->d.length, node[f].len);
	hiput(fs, ip);
	clean("write");
}

static void
optrunc(void)
{
	Hinode *ip;
	u64 len;
	int f;

	f = pick(0, 1);
	if(f < 0)
		return;
	switch(rnd(3)){
	case 0: len = 0; break;
	case 1: len = rnd(node[f].len + 1); break;
	default: len = node[f].len + rnd(10000); break;
	}
	if(crashing)
		keepver(f);
	ip = get(f);
	if(waserror()){
		strcpy(err, herrstr());
		hiput(fs, ip);
		clean("truncate");
		expect("truncate", Efull, nil);
		return;
	}
	htrunc(fs, ip, len);
	poperror();
	if(len > node[f].len)
		modelextend(&node[f], len);
	node[f].len = len;
	if(ip->d.length != len)
		fail("truncate: length %llu", ip->d.length);
	hiput(fs, ip);
	clean("truncate");
}

static void
opremove(void)
{
	Hinode *dp;
	int f, full;

	f = pick(1, 1);
	if(f <= 0)
		return;
	full = node[f].isdir && haskids(f);
	if(crashing && !node[f].isdir)
		keepver(f);
	dp = get(node[f].parent);
	if(waserror()){
		strcpy(err, herrstr());
		hiput(fs, dp);
		clean("remove");
		expect("remove", full ? Enotempty : "", nil);
		return;
	}
	hremove(fs, dp, node[f].name);
	poperror();
	if(full)
		fail("remove: a directory with files in it");
	hiput(fs, dp);
	free(node[f].data);
	memset(&node[f], 0, sizeof node[f]);
	clean("remove");
}

static void
oprename(void)
{
	Hinode *dp;
	char name[16];
	int f, other;

	f = pick(1, 1);
	if(f <= 0)
		return;
	snprint(name, sizeof name, "%c%llu", node[f].isdir ? 'd' : 'f', rnd(40));
	other = find(node[f].parent, name);
	dp = get(node[f].parent);
	if(waserror()){
		strcpy(err, herrstr());
		hiput(fs, dp);
		clean("rename");
		expect("rename", other >= 0 && other != f ? Eexist : Efull, nil);
		return;
	}
	hrename(fs, dp, node[f].name, name);
	poperror();
	if(other >= 0 && other != f)
		fail("rename onto %s", name);
	strcpy(node[f].name, name);
	hiput(fs, dp);
	clean("rename");
}

static void
compare(int f)
{
	Hinode *ip;
	u64 off, n;
	long r;

	if(anyerror && fs->broken)
		return;		/* it may be anything now: it says so */
	ip = get(f);
	if(waserror()){
		hiput(fs, ip);
		nexterror();
	}
	if(ip->d.length != node[f].len)
		fail("inode %llu: length %llu, should be %llu", ip->d.ino, ip->d.length, node[f].len);
	for(off = 0; off < node[f].len; off += n){
		n = node[f].len - off;
		if(n > Maxwrite)
			n = Maxwrite;
		r = hread(fs, ip, buf, n, off);
		if((u64)r != n || memcmp(buf, node[f].data + off, n) != 0)
			fail("inode %llu: contents differ at %llu", ip->d.ino, off);
	}
	r = hread(fs, ip, buf, 10, node[f].len);
	if(r != 0)
		fail("read past the end: %ld", r);
	poperror();
	hiput(fs, ip);
	clean("read");
}

static void
listing(int d)
{
	Hinode *dp;
	Hdirent e;
	u64 off;
	int n, want, i, k;

	if(anyerror && fs->broken)
		return;
	dp = get(d);
	if(waserror()){
		hiput(fs, dp);
		nexterror();
	}
	n = 0;
	off = 0;
	while(hdirnext(fs, dp, &off, &e)){
		k = find(d, e.name);
		if(k < 0 || node[k].ino != e.ino)
			fail("directory %llu has '%s' (%llu), which it shouldn't", dp->d.ino, e.name, e.ino);
		if(hlookup(fs, dp, e.name, e.namelen) != e.ino)
			fail("lookup of %s", e.name);
		n++;
	}
	want = 0;
	for(i = 0; i < Nnode; i++)
		if(i != d && node[i].used && node[i].parent == d)
			want++;
	if(n != want)
		fail("directory %llu: %d entries, should be %d", dp->d.ino, n, want);
	poperror();
	hiput(fs, dp);
	clean("list");
}

static void
everything(void)
{
	int i;

	for(i = 0; i < Nnode; i++)
		if(node[i].used){
			if(node[i].isdir)
				listing(i);
			else
				compare(i);
		}
}

static void
mount(void)
{
	if(waserror())
		fail("mount: %s", herrstr());
	fs = hmount(dev, 0);
	poperror();
}

static void
remount(int forget)
{
	if(waserror())
		fail("unmount: %s", herrstr());
	hunmount(fs);
	poperror();
	clean("unmount");
	if(forget)
		bforget(dev);
	check("an unmount");
	mount();
}

static void
randomops(long steps)
{
	for(step = 0; step < steps; step++){
		hosttime += 1000;
		switch(rnd(12)){
		case 0: case 1: case 2: opcreate(); break;
		case 3: case 4: case 5: opwrite(); break;
		case 6: optrunc(); break;
		case 7: opremove(); break;
		case 8: oprename(); break;
		case 9: { int f = pick(0, 1); if(f >= 0) compare(f); } break;
		case 10: { int d = pick(1, 0); if(d >= 0) listing(d); } break;
		case 11:
			if(rnd(20) == 0){
				remount(rnd(2));
				everything();
			}
			break;
		}
		if(fs->broken)
			fail("broken with no fault: %s", err);
	}
	remount(1);
	everything();
}

/* Reads fail at random from now on (faultrate in 1,000). */
static int
fault(Bdev *d, uvlong no, int write)
{
	USED(d);
	USED(no);
	if(write && !writefaults)
		return 0;
	/* a sync writes many blocks: fail fewer, so some syncs work */
	if((int)rnd(write && faultrate < 1000 ? 20000 : 1000) < faultrate){
		nfaults++;
		return 1;
	}
	return 0;
}

/* A sync with writes failing: if one does, no more changes. */
static void
opsync(void)
{
	writefaults = 1;
	if(waserror()){
		writefaults = 0;
		if(!fs->broken)
			fail("a write failed, and the file system still takes changes");
		nexterror();
	}
	hsync(fs);
	poperror();
	writefaults = 0;
}

static Node	savednode[Nnode];
static int	nbroken, nepisode;

static void
snapshot(uchar *saved)
{
	int i;

	memmove(saved, mem, nblock * Hbsize);
	memmove(savednode, node, sizeof node);
	for(i = 0; i < Nnode; i++)
		if(node[i].data != nil){
			savednode[i].data = malloc(node[i].len ? node[i].len : 1);
			if(savednode[i].data == nil)
				fail("no memory");
			memmove(savednode[i].data, node[i].data, node[i].len);
		}
}

static void
restore(uchar *saved)
{
	int i;

	memmove(mem, saved, nblock * Hbsize);
	for(i = 0; i < Nnode; i++)
		free(node[i].data);
	memmove(node, savednode, sizeof node);
}

static void
unsnapshot(void)
{
	int i;

	for(i = 0; i < Nnode; i++)
		free(savednode[i].data);
}

/*
 * Operations with reads failing, until the file system says it can
 * change no more or 100 have been done. Each must work or fail: an
 * operation that failed before changing anything left no trace, so if
 * it never said so, the file system must be the model then, on the disk
 * too. If it did, nothing reached the disk (there's no bsync while the
 * faults are on), so it's put back as it was before, and the model.
 */
static void
episode(uchar *saved, long *steps)
{
	int k;

	snapshot(saved);
	faultrate = 50 + rnd(150);
	dev->fault = fault;
	anyerror = 1;
	for(k = 0; k < 100 && !fs->broken && *steps > 0; k++, step++, (*steps)--){
		if(rnd(3) == 0)
			bforget(dev);
		if(waserror()){
			baselab = 0;
			clean("a fault");
			continue;
		}
		baselab = 1;
		switch(rnd(8)){
		case 0: opcreate(); break;
		case 1: opwrite(); break;
		case 2: optrunc(); break;
		case 3: opremove(); break;
		case 4: oprename(); break;
		case 5: { int f = pick(0, 1); if(f >= 0) compare(f); } break;
		case 6: { int d = pick(1, 0); if(d >= 0) listing(d); } break;
		case 7: opsync(); break;
		}
		poperror();
		baselab = 0;
	}
	dev->fault = nil;
	anyerror = 0;
	nepisode++;
	if(!fs->broken){
		everything();
		remount(1);
		everything();
		unsnapshot();
		return;
	}
	/* let it go without writing, which also says no inode was left held */
	nbroken++;
	fs->rdonly = 1;
	if(waserror())
		fail("after the faults: %s", herrstr());
	hunmount(fs);
	poperror();
	bcrash(dev);
	restore(saved);
	mount();
	check("faults");
	everything();
}

static void
faults(long steps)
{
	uchar *saved;

	remount(1);
	saved = malloc(nblock * Hbsize);
	if(saved == nil)
		fail("no memory");
	step = 0;
	while(steps > 0)
		episode(saved, &steps);
	free(saved);
	if(nfaults == 0 || nbroken == 0 || nbroken == nepisode)
		fail("%d faults, %d of %d episodes ended read only", nfaults, nbroken, nepisode);
}

/* A directory block damaged on the disk: found, not used. */
static void
damage(void)
{
	Hinode *dp;
	char name[16];
	u64 blk;
	Hinode *ip;
	int i, n;

	/* room: the random operations may have filled the disk */
	for(i = 0; i < Nnode; i++)
		if(node[i].used && !node[i].isdir){
			ip = get(i);
			htrunc(fs, ip, 0);
			hiput(fs, ip);
			node[i].len = 0;
		}
	/* a directory of more than a block */
	remount(1);
	dp = get(0);
	if(waserror())
		fail("big directory: %s", herrstr());
	for(i = 0; i < 400; i++){
		snprint(name, sizeof name, "many%03d", i);
		hiput(fs, hcreate(fs, dp, name, 0644, 0));
	}
	poperror();
	if(dp->d.flags & Finline)
		fail("400 entries, still inline");
	blk = hbmap(fs, dp, dp->nblk - 1);
	hiput(fs, dp);
	remount(1);
	mem[blk*Hbsize + 100] ^= 0x40;
	bforget(dev);
	dp = get(0);
	if(!waserror()){
		hlookup(fs, dp, "nothing", 7);
		fail("a damaged block read without complaint");
	}
	snprint(name, sizeof name, "%llu", blk);
	if(strstr(herrstr(), "bad block") == nil || strstr(herrstr(), name) == nil)
		fail("damaged block %llu: error '%s'", blk, herrstr());
	hiput(fs, dp);
	clean("damage");
	if(waserror())
		fail("unmount: %s", herrstr());
	hunmount(fs);
	poperror();
	print("hearthtest: the damaged block, as hearthck says it:\n");
	n = hcheck(dev, 0);
	if(n == 0)
		fail("hearthck found nothing wrong with a damaged block");
	mem[blk*Hbsize + 100] ^= 0x40;
	bforget(dev);
	check("the repair");
	mount();
	dp = get(0);
	if(waserror())
		fail("big directory: %s", herrstr());
	for(i = 0; i < 400; i++){
		snprint(name, sizeof name, "many%03d", i);
		hremove(fs, dp, name);
	}
	poperror();
	hiput(fs, dp);
	clean("damage");
}

/* hearthck finds problems in it now, then none once it's put back. */
static void
ckbad(char *what, int want)
{
	int n;

	print("hearthtest: %s, as hearthck says it:\n", what);
	n = hcheck(dev, 0);
	if((n == 0) != (want == 0))
		fail("%s: hearthck found %d problems", what, n);
}

/* a write the disk was given */
typedef struct Wlog Wlog;
struct Wlog {
	u64	no;
	uchar	*data;
};

static u64
slotblock(u64 ino)
{
	return hbmap(fs, &fs->inotab, ino / Hinoperblk);
}

/*
 * What the kernel review found (2026-11-25), each kept found: an inline
 * length past the inode, trusted; a file made in a removed directory; a
 * write behind that failed, then the disk marked clean; a name twice.
 */
static void
review(void)
{
	Hinode *dp, *ip, *sub;
	Hdinode d;
	Hfs *f2;
	uchar *p;
	u64 ino, blk, off;
	int bad;

	remount(1);
	dp = get(0);
	if(waserror())
		fail("review: %s", herrstr());

	/* an inline file whose length says 3000, its CRC right */
	ip = hcreate(fs, dp, "inl", 0644, 0);
	hwrite(fs, ip, "ten bytes!", 10, 0);
	ino = ip->d.ino;
	hiput(fs, ip);
	blk = slotblock(ino);
	poperror();
	hiput(fs, dp);
	remount(1);
	p = mem + blk*Hbsize + (ino % Hinoperblk)*Hinosize;
	if(hinodeunpack(&d, p, ino) < 0 || (d.flags & Finline) == 0)
		fail("review: inode %llu isn't inline", ino);
	d.length = 3000;
	hinodepack(p, &d);
	bforget(dev);
	if(!waserror()){
		hiput(fs, higet(fs, ino));
		fail("review: an inline length of 3000 trusted");
	}
	if(strstr(herrstr(), "bad inode") == nil)
		fail("review: inline length: '%s'", herrstr());
	clean("review");
	hunmount(fs);
	ckbad("an inline length past the inode", 1);
	d.length = 10;
	hinodepack(p, &d);
	bforget(dev);
	check("the inline length put back");
	mount();

	/* a directory removed while held, then a file made in it */
	dp = get(0);
	if(waserror())
		fail("review: %s", herrstr());
	sub = hcreate(fs, dp, "gone", DMDIR|0755, 0);
	hremove(fs, dp, "gone");
	poperror();
	if(!waserror()){
		hiput(fs, hcreate(fs, sub, "orphan", 0644, 0));
		fail("review: made a file in a removed directory");
	}
	strcpy(err, herrstr());
	expect("a file in a removed directory", Enonexist, nil);
	hiput(fs, sub);

	/* the same name twice in a directory */
	if(waserror())
		fail("review: %s", herrstr());
	sub = hcreate(fs, dp, "dup", DMDIR|0755, 0);
	hiput(fs, hcreate(fs, sub, "a", 0644, 0));
	hiput(fs, hcreate(fs, sub, "b", 0644, 0));
	poperror();
	if((sub->d.flags & Finline) == 0)
		fail("review: dup isn't inline");
	off = hrecsize(1);			/* b's record, after a's */
	if(sub->d.map[off + Hdirhdr] != 'b')
		fail("review: b isn't second");
	sub->d.map[off + Hdirhdr] = 'a';
	hiupdate(fs, sub);
	hiput(fs, sub);
	hiput(fs, dp);
	hunmount(fs);
	ckbad("a name twice", 1);
	mount();
	dp = get(0);
	sub = higet(fs, hlookup(fs, dp, "dup", 3));
	sub->d.map[off + Hdirhdr] = 'b';
	hiupdate(fs, sub);
	if(waserror())
		fail("review: %s", herrstr());
	hremove(fs, sub, "a");
	hremove(fs, sub, "b");
	hiput(fs, sub);
	hremove(fs, dp, "dup");
	hremove(fs, dp, "inl");
	poperror();
	hiput(fs, dp);
	remount(1);

	/* a write behind that fails: changes refused, and the unmount doesn't say clean */
	dp = get(0);
	if(waserror())
		fail("review: %s", herrstr());
	hiput(fs, hcreate(fs, dp, "lost", 0644, 0));
	poperror();
	hiput(fs, dp);
	faultrate = 1000;
	writefaults = 1;
	dev->fault = fault;
	bad = 0;
	if(waserror())
		bad = 1;
	else{
		hsync(fs);
		poperror();
	}
	dev->fault = nil;
	writefaults = 0;
	if(!bad || !fs->broken)
		fail("review: a sync whose writes failed: error %d, broken %d", bad, fs->broken);
	if(waserror())
		fail("review: unmount after a failed sync: %s", herrstr());
	hunmount(fs);
	poperror();
	if(waserror())
		fail("review: mount: %s", herrstr());
	f2 = hmount(dev, 1);
	poperror();
	if(!f2->unclean)
		fail("review: marked clean after a write was lost");
	hunmount(f2);
	clean("review");
	check("the lost write (nothing reached the disk)");
	mount();
	everything();
}

/*
 * hhalt, the machine ending with the file system mounted and a file
 * held: nothing to replay at the next mount, which finds it clean, the
 * file there; and no changes taken after it. The second time the file
 * was removed while held: hearthck finds nothing wrong, and the next
 * mount that may write frees it. The disk is put back as it was after
 * each.
 */
static void
halts(void)
{
	uchar *saved;
	Hinode *dp, *ip, *rp;
	Hfs *f2;
	u64 nfree, ninode;
	int i, found;

	remount(1);
	nfree = fs->sb.nfree;
	ninode = fs->sb.ninode;
	saved = malloc(nblock * Hbsize);
	if(saved == nil)
		fail("no memory");
	memmove(saved, mem, nblock * Hbsize);
	for(i = 0; i < 2; i++){
		if(waserror())
			fail("halt: %s", herrstr());
		dp = get(0);
		ip = hcreate(fs, dp, "halted", 0644, 0);
		hwrite(fs, ip, "still here", 10, 0);
		if(i == 1)
			hremove(fs, dp, "halted");
		hhalt(fs);
		poperror();
		if(!fs->rdonly)
			fail("halt: still taking changes");
		if(!waserror()){
			hiput(fs, hcreate(fs, dp, "after", 0644, 0));
			fail("halt: a create after it");
		}
		clean("a create after a halt");
		hiput(fs, ip);
		hiput(fs, dp);
		if(waserror())
			fail("halt: unmount: %s", herrstr());
		hunmount(fs);
		poperror();
		clean("halt");
		bforget(dev);
		if(waserror())
			fail("halt: mount: %s", herrstr());
		f2 = hmount(dev, 1);
		rp = higet(f2, Iroot);
		found = hlookup(f2, rp, "halted", 6) != 0;
		hiput(f2, rp);
		poperror();
		if(f2->nreplayed != 0)
			fail("halt %d: %llu transactions replayed", i, (unsigned long long)f2->nreplayed);
		if(f2->unclean)
			fail("halt %d: unclean", i);
		if(found != (i == 0))
			fail("halt %d: the file %sfound", i, found ? "" : "not ");
		hunmount(f2);
		check("a halt");
		if(i == 1){
			mount();
			if(fs->sb.nfree != nfree || fs->sb.ninode != ninode)
				fail("halt: the removed file not freed: %llu blocks and %llu inodes, not %llu and %llu",
					fs->sb.nfree, fs->sb.ninode, nfree, ninode);
			hunmount(fs);
			check("a mount after a halt");
		}
		memmove(mem, saved, nblock * Hbsize);
		bforget(dev);
		mount();
	}
	free(saved);
}

static Wlog	*wlog;
static long	nwlog, maxwlog;
static void	logwrite(Bdev*, uvlong, uchar*);

/* Is it metadata, by its own trailer: the superblock, a directory's... a journal's? */
static int
ismeta(uchar *p, u64 no)
{
	int k;

	for(k = Ksuper; k <= Kjcommit; k++)
		if(hsealed(p, no, k))
			return 1;
	return 0;
}

/* Block no of m as a write of data that was cut short leaves it: some of its sectors. */
static void
tear(uchar *m, u64 no, uchar *data)
{
	int s;

	for(s = 0; s < 8; s++)
		if(rnd(2))
			memmove(m + no*Hbsize + s*512, data + s*512, 512);
}

/*
 * Files and directories removed while open, the machine stopped at any
 * write after: the next mount has none of them, and their blocks and
 * inodes back. And with some closed before that, in any order.
 */
static void
orphantest(void)
{
	uchar *base, *m2;
	Hinode *dp, *ip[6];
	Hdinode d;
	Bdev *d2;
	Hfs *f2;
	char name[16];
	u64 nfree, ninode;
	long K, i;
	int k, j, round;

	base = malloc(nblock * Hbsize);
	m2 = malloc(nblock * Hbsize);
	if(base == nil || m2 == nil)
		fail("no memory");
	for(round = 0; round < 6; round++){
		remount(1);
		if(waserror())
			fail("orphans: %s", herrstr());
		dp = get(0);
		for(k = 0; k < 6; k++){
			snprint(name, sizeof name, "orphan%d", k);
			ip[k] = hcreate(fs, dp, name, k == 2 ? DMDIR|0755 : 0644, 0);
			if(k != 2)
				hwrite(fs, ip[k], buf, k*5000, 0);
		}
		hsync(fs);
		hcheckpoint(fs);
		memmove(base, mem, nblock * Hbsize);
		dev->logwrite = logwrite;
		for(k = 0; k < 6; k++){
			snprint(name, sizeof name, "orphan%d", k);
			hremove(fs, dp, name);
		}
		hsync(fs);
		/* those closed, and then the rest still open at the end */
		for(k = 0; k < 6; k++){
			j = (k*5 + round) % 6;
			if(k < round){
				hiput(fs, ip[j]);
				ip[j] = nil;
			}
		}
		hsync(fs);
		/* at the end, whatever is left to free is in the list, in the order of the removes */
		j = 0;
		for(k = 0; k < 6; k++)
			if(ip[k] != nil)
				j++;
		if((fs->sb.orphan != 0) != (j > 0))
			fail("orphans: %d open and the list begins %llu", j, fs->sb.orphan);
		dev->logwrite = nil;
		poperror();
		for(K = 0; K <= nwlog; K++){
			memmove(m2, base, nblock * Hbsize);
			for(i = 0; i < K; i++)
				memmove(m2 + wlog[i].no*Hbsize, wlog[i].data, Hbsize);
			d2 = bdevmem(m2, nblock);
			if(waserror())
				fail("orphans: stopped at %ld: %s", K, herrstr());
			f2 = hmount(d2, 0);
			nfree = f2->sb.nfree;
			ninode = f2->sb.ninode;
			hunmount(f2);
			poperror();
			k = hcheck(d2, 0);
			if(k != 0)
				fail("orphans: stopped at %ld: hearthck found %d problems", K, k);
			bdevclose(d2);
		}
		/* the last was of all of them removed: what it has, this has once they're closed */
		if(waserror())
			fail("orphans: %s", herrstr());
		for(k = 0; k < 6; k++)
			hiput(fs, ip[k]);
		if(fs->sb.orphan != 0)
			fail("orphans: all closed, and the list has %llu", fs->sb.orphan);
		hsync(fs);
		if(fs->sb.nfree != nfree || fs->sb.ninode != ninode)
			fail("orphans: %llu blocks free and %llu inodes after a crash, %llu and %llu without",
				nfree, ninode, fs->sb.nfree, fs->sb.ninode);
		hiput(fs, dp);
		poperror();
		for(i = 0; i < nwlog; i++)
			free(wlog[i].data);
		nwlog = 0;
		clean("orphans");
	}
	/* a list that names what isn't one: the mount says so, and hearthck */
	remount(1);
	dp = get(0);
	ip[0] = hcreate(fs, dp, "innocent", 0644, 0);
	fs->sb.orphan = ip[0]->d.ino;
	fs->sbdirty = 1;
	d = ip[0]->d;
	hiput(fs, ip[0]);
	hiput(fs, dp);
	hunmount(fs);
	ckbad("a file in the list of removed ones", 1);
	print("hearthtest: and as the mount says it:\n");
	mount();
	dp = get(0);
	if(hlookup(fs, dp, "innocent", 8) != d.ino)
		fail("orphans: a file in the list by mistake, freed");
	hremove(fs, dp, "innocent");
	hiput(fs, dp);
	fs->sb.orphan = 0;
	fs->sbdirty = 1;
	remount(1);
	free(base);
	free(m2);
}

/*
 * Every write of a mount, some changes, a commit, a checkpoint and an
 * unmount, torn: the superblock's are what matter, since the rest the
 * journal covers. It mounts each time.
 */
static void
torn(void)
{
	uchar *base, *m2;
	Hinode *dp;
	Bdev *d2;
	Hfs *f2;
	long K, i;
	int n, ntorn, t;

	base = malloc(nblock * Hbsize);
	m2 = malloc(nblock * Hbsize);
	if(base == nil || m2 == nil)
		fail("no memory");
	remount(1);
	hunmount(fs);
	memmove(base, mem, nblock * Hbsize);
	dev->logwrite = logwrite;
	mount();
	for(i = 0; i < 3; i++){
		dp = get(0);
		hiput(fs, hcreate(fs, dp, i == 0 ? "torn0" : i == 1 ? "torn1" : "torn2", 0644, 0));
		hiput(fs, dp);
		hsync(fs);
		bsync(dev);
		if(i == 1)
			hcheckpoint(fs);
	}
	hunmount(fs);
	dev->logwrite = nil;
	ntorn = 0;
	for(K = 0; K < nwlog; K++){
		if(!ismeta(wlog[K].data, wlog[K].no))
			continue;
		for(t = 0; t < (wlog[K].no == 1 ? 20 : 2); t++){
			memmove(m2, base, nblock * Hbsize);
			for(i = 0; i < K; i++)
				memmove(m2 + wlog[i].no*Hbsize, wlog[i].data, Hbsize);
			tear(m2, wlog[K].no, wlog[K].data);
			d2 = bdevmem(m2, nblock);
			if(waserror())
				fail("torn: write %ld, of block %llu: %s", K, wlog[K].no, herrstr());
			f2 = hmount(d2, 0);
			ntorn += f2->torn;
			hunmount(f2);
			poperror();
			n = hcheck(d2, 0);
			if(n != 0)
				fail("torn: write %ld, of block %llu: hearthck found %d problems", K, wlog[K].no, n);
			bdevclose(d2);
		}
	}
	if(ntorn == 0)
		fail("torn: no mount needed the superblock's copy");
	/* but a copy isn't believed when block 1 is another file system's */
	memmove(m2, mem, nblock * Hbsize);
	memset(m2 + Hbsize, 0, Hbsize);
	d2 = bdevmem(m2, nblock);
	if(!waserror()){
		hmount(d2, 0);
		fail("torn: mounted from the copy with no superblock");
	}
	bdevclose(d2);
	memmove(m2, mem, nblock * Hbsize);
	m2[Hbsize + 24] ^= 1;		/* its UUID */
	d2 = bdevmem(m2, nblock);
	if(!waserror()){
		hmount(d2, 0);
		fail("torn: mounted from another file system's copy");
	}
	bdevclose(d2);
	for(i = 0; i < nwlog; i++)
		free(wlog[i].data);
	nwlog = 0;
	free(base);
	free(m2);
	mount();
	dp = get(0);
	hremove(fs, dp, "torn0");
	hremove(fs, dp, "torn1");
	hremove(fs, dp, "torn2");
	hiput(fs, dp);
	remount(1);
}

/*
 * Large directories, more than have indexes at once: names made,
 * renamed, removed and looked for, against a table of which are there;
 * what a lookup says is what reading every entry says.
 */
enum {
	Nbig	= Hnidx + 3,
	Nbigname = 600,
};

static void
bigname(char *s, int d, int i, int gen)
{
	snprint(s, 64, "n%d.%d.%.*s", i, gen, (i*7 + d) % 40, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx");
}

static void
bigdirs(void)
{
	static u64 ino[Nbig][Nbigname];
	static int gen[Nbig][Nbigname];
	Hinode *root, *dp, *ip, *big[Nbig];
	Hdirent e;
	char name[64], new[64];
	u64 off, n, got;
	int d, i, k, most;

	phase = "big directories";
	step = 0;
	/* room */
	for(i = 0; i < Nnode; i++)
		if(node[i].used && !node[i].isdir){
			dp = get(i);
			htrunc(fs, dp, 0);
			hiput(fs, dp);
			node[i].len = 0;
		}
	remount(1);
	if(waserror())
		fail("%s", herrstr());
	baselab = 1;
	memset(ino, 0, sizeof ino);
	root = get(0);
	for(d = 0; d < Nbig; d++){
		snprint(name, sizeof name, "big%d", d);
		big[d] = hcreate(fs, root, name, DMDIR|0755, 0);
	}
	most = nblock > 2000 ? Nbigname : 200;
	for(step = 0; step < 12000; step++){
		d = rnd(4) ? rnd(3) : rnd(Nbig);	/* some more than others */
		i = rnd(most);
		if(step % 1000 < 400)
			i = step % most;	/* a run of them */
		k = rnd(10);
		bigname(name, d, i, gen[d][i]);
		if(k < 6 && ino[d][i] == 0){
			ip = hcreate(fs, big[d], name, 0644, 0);
			ino[d][i] = ip->d.ino;
			hiput(fs, ip);
		}else if(k == 6 && ino[d][i] != 0){
			hremove(fs, big[d], name);
			ino[d][i] = 0;
		}else if(k == 7 && ino[d][i] != 0){
			gen[d][i]++;
			bigname(new, d, i, gen[d][i]);
			hrename(fs, big[d], name, new);
		}else{
			got = hlookup(fs, big[d], name, strlen(name));
			if(got != ino[d][i])
				fail("%s in directory %d is %llu, not %llu", name, d, got, ino[d][i]);
			bigname(new, d, i, gen[d][i] + 1);
			if(hlookup(fs, big[d], new, strlen(new)) != 0)
				fail("%s found, and not there", new);
		}
		if(rnd(2000) == 0)
			fs->idx[rnd(Hnidx)].vers++;		/* made again */
		if(rnd(3000) == 0){
			/* half of the index's table gone: it fills, and is made again */
			for(k = 0; k < Hnidx; k++)
				if(fs->idx[k].v != nil)
					fs->idx[k].used = fs->idx[k].cap;
		}
		clean("big directories");
	}
	if(fs->nidxmade > 12000/40)
		fail("%llu indexes made in 12000 operations", fs->nidxmade);
	k = 0;
	for(i = 0; i < Hnidx; i++)
		k += fs->idx[i].v != nil;
	if(k < Hnidx/2)
		fail("only %d directories indexed", k);
	for(d = 0; d < Nbig; d++){
		n = 0;
		for(i = 0; i < most; i++){
			bigname(name, d, i, gen[d][i]);
			if(hlookup(fs, big[d], name, strlen(name)) != ino[d][i])
				fail("at the end, %s in directory %d", name, d);
			n += ino[d][i] != 0;
		}
		for(off = 0; hdirnext(fs, big[d], &off, &e); n--)
			if(sscanf(e.name, "n%d.", &i) != 1 || ino[d][i] != e.ino)
				fail("directory %d has %s, which it shouldn't", d, e.name);
		if(n != 0)
			fail("directory %d: %lld entries missing", d, (vlong)n);
		for(i = 0; i < most; i++)
			if(ino[d][i] != 0){
				bigname(name, d, i, gen[d][i]);
				if(i % 2){
					/* as hearthck -f does, by where it is */
					off = 0;
					while(hdirnext(fs, big[d], &off, &e) && e.ino != ino[d][i])
						;
					hdirdelat(fs, big[d], e.at);
					hdiradd(fs, big[d], "back", 4, e.ino, Tfile);
					hremove(fs, big[d], "back");
				}else
					hremove(fs, big[d], name);
				if(hlookup(fs, big[d], name, strlen(name)) != 0)
					fail("%s removed and still in directory %d", name, d);
			}
		snprint(name, sizeof name, "big%d", d);
		hremove(fs, root, name);
		hiput(fs, big[d]);
	}
	/* room given back is used again */
	big[0] = hcreate(fs, root, "steady", DMDIR|0755, 0);
	for(i = 0; i < 400; i++){
		snprint(name, sizeof name, "s%03d", i);
		hiput(fs, hcreate(fs, big[0], name, 0644, 0));
	}
	off = big[0]->d.length;
	for(k = 0; k < 2000; k++){
		i = rnd(400);
		snprint(name, sizeof name, "s%03d", i);
		hremove(fs, big[0], name);
		hiput(fs, hcreate(fs, big[0], name, 0644, 0));
	}
	if(big[0]->d.length != off)
		fail("a directory of %llu bytes grew to %llu and has no more in it", off, big[0]->d.length);
	for(i = 0; i < 400; i++){
		snprint(name, sizeof name, "s%03d", i);
		hremove(fs, big[0], name);
	}
	hremove(fs, root, "steady");
	hiput(fs, big[0]);
	/* one too large for the tables: searched all the same, and the others keep theirs */
	big[0] = hcreate(fs, root, "toobig", DMDIR|0755, 0);
	for(i = 0; i < 400; i++){
		snprint(name, sizeof name, "t%d", i);
		hiput(fs, hcreate(fs, big[0], name, 0644, 0));
	}
	for(i = 0; i < Hnidx; i++)
		if(fs->idx[i].ino == big[0]->d.ino){
			free(fs->idx[i].v);
			free(fs->idx[i].room);
			fs->idx[i].v = nil;
			fs->idx[i].room = nil;
			fs->idx[i].cap = fs->idx[i].used = fs->idx[i].nblk = fs->idx[i].maxblk = 0;
		}
	for(i = 0; i < 400; i++){
		snprint(name, sizeof name, "t%d", i);
		if(hlookup(fs, big[0], name, strlen(name)) == 0)
			fail("%s not found with no index", name);
		hremove(fs, big[0], name);
		snprint(name, sizeof name, "u%d", i);
		hiput(fs, hcreate(fs, big[0], name, 0644, 0));
	}
	for(i = 0; i < 400; i++){
		snprint(name, sizeof name, "u%d", i);
		hremove(fs, big[0], name);
	}
	hremove(fs, root, "toobig");
	hiput(fs, big[0]);
	hiput(fs, root);
	poperror();
	baselab = 0;
	clean("big directories");
	remount(1);
	everything();
}

/* Everything under dp read: a broken thing is an error. */
static void
readall(Hfs *f, u64 ino, int depth)
{
	Hinode *dp;
	Hdirent e;
	u64 off;
	long n;

	if(depth > 100)
		fail("mending: directories 100 deep");
	dp = higet(f, ino);
	if((dp->d.mode & DMDIR) == 0){
		for(off = 0; (n = hread(f, dp, buf, sizeof buf, off)) > 0; off += n)
			;
		if(off != dp->d.length)
			fail("mending: inode %llu: read %llu of %llu bytes", ino, off, dp->d.length);
	}else
		for(off = 0; hdirnext(f, dp, &off, &e); )
			readall(f, e.ino, depth+1);
	hiput(f, dp);
}

static void
reseal(uchar *m, u64 no)
{
	uchar *p;

	p = m + no*Hbsize;
	hseal(p, no, hg32(p + Hcontents + 8));
}

static void
recrc(uchar *p)
{
	hp32(p + 252, crc32c(0, p, 252));
}

/* some file (or directory, of blocks or inline) of those in use: held, or nil */
static Hinode*
someinode(Hfs *f, int dir, int blocks)
{
	Hinode *ip;
	u64 ino;
	int tries;

	for(tries = 0; tries < 300; tries++){
		ino = Ifirst + rnd(f->inotab.d.length / Hinosize - Ifirst);
		if(!hbmapget(f, Iimap, ino))
			continue;
		if(waserror())
			continue;	/* it's been damaged already */
		ip = higet(f, ino);
		poperror();
		if(((ip->d.mode & DMDIR) != 0) == dir && (!blocks || (ip->d.flags & Finline) == 0))
			return ip;
		hiput(f, ip);
	}
	return nil;
}

static u64	wrongino, wrongparent;
static int	nwrong;

/* a's entry in its parent taken out, and its parent said to be another */
static void
unname(Hfs *f, Hinode *a, u64 parent)
{
	Hinode *dp;
	Hdirent e;
	u64 off;

	dp = higet(f, a->d.parent);
	for(off = 0; hdirnext(f, dp, &off, &e); )
		if(e.ino == a->d.ino){
			hdirdelat(f, dp, e.at);
			break;
		}
	hiput(f, dp);
	a->d.parent = parent;
	hiupdate(f, a);
}

/*
 * The file system on d made wrong in one of the ways that take Hearth's
 * own code, not bytes changed here and there, to make: everything it has
 * still reads, and is sealed.
 */
static void
wrong(Bdev *d, int how)
{
	Hinode *a, *b, *dp, *dq;
	Hdirent e;
	Hfs *f;
	u64 off, x;
	u32 got;
	Hext ext;
	int i;

	f = hmount(d, 0);
	f->txmax = ~0ULL;
	a = someinode(f, 0, how >= 10 && how <= 15);
	b = someinode(f, 0, 1);
	dp = someinode(f, 1, 0);
	dq = someinode(f, 1, 0);
	off = 0;
	if(a == nil || b == nil || dp == nil || dq == nil)
		goto out;
	htxbegin(f);
	switch(how){
	case 0:		/* a file in two directories: it stays in its parent */
		hdiradd(f, dp, "again", 5, a->d.ino, Tfile);
		wrongino = a->d.ino;
		wrongparent = a->d.parent;
		break;
	case 1:		/* a name twice in a directory; the second's file is, or isn't, in another too */
		if(a->d.parent != dp->d.ino && hdirnext(f, dp, &off, &e)){
			hdiradd(f, dp, e.name, e.namelen, a->d.ino, Tfile);
			if(rnd(2))
				unname(f, a, dp->d.ino);
		}
		break;
	case 2:		/* an entry of the wrong type */
		if(hdirnext(f, dp, &off, &e)){
			hdirdelat(f, dp, e.at);
			hdiradd(f, dp, e.name, e.namelen, e.ino, e.type == Tdir ? Tfile : Tdir);
		}
		break;
	case 3:		/* a name no file can have */
		if(a->d.parent == dp->d.ino)
			break;
		hdiradd(f, dp, "a/b", 3, a->d.ino, Tfile);
		unname(f, a, dp->d.ino);
		break;
	case 4:		/* an entry for what isn't in use, or never was */
		hdiradd(f, dp, "ghost", 5, rnd(3) ? 500000 + rnd(1000) : rnd(Ifirst), Tfile);
		break;
	case 5:		/* a parent that isn't */
		(rnd(2) ? a : dp)->d.parent = rnd(f->inotab.d.length / Hinosize);
		hiupdate(f, a);
		hiupdate(f, dp);
		break;
	case 6:		/* the root's */
		b = (hiput(f, b), higet(f, Iroot));
		b->d.parent = dp->d.ino;
		hiupdate(f, b);
		break;
	case 7:		/* an owner with no name */
		a->d.uid = 1000000;
		a->d.muid = 1000001;
		hiupdate(f, a);
		break;
	case 8:		/* a file, or a directory with what's in it, in no directory */
		a = (hiput(f, a), rnd(2) ? someinode(f, 1, 0) : someinode(f, 0, 0));
		if(a == nil || a->d.ino == Iroot)
			break;
		dq = (hiput(f, dq), higet(f, a->d.parent));
		while(hdirnext(f, dq, &off, &e))
			if(e.ino == a->d.ino){
				hdirdelat(f, dq, e.at);
				break;
			}
		break;
	case 9:		/* a directory in one that's in it, or itself */
		if(dp->d.ino < Ifirst)
			break;
		dq = (hiput(f, dq), higet(f, dp->d.parent));
		while(hdirnext(f, dq, &off, &e))
			if(e.ino == dp->d.ino){
				hdirdelat(f, dq, e.at);
				break;
			}
		b = (hiput(f, b), someinode(f, 1, 0));
		for(i = 0; i < 300 && b != nil && b->d.parent != dp->d.ino; i++)
			b = (hiput(f, b), someinode(f, 1, 0));
		if(b == nil || b->d.parent != dp->d.ino)
			b = (hiput(f, b), higet(f, dp->d.ino));
		hdiradd(f, b, "round", 5, dp->d.ino, Tdir);
		dp->d.parent = b->d.ino;
		hiupdate(f, dp);
		break;
	case 10:	/* longer than its blocks, or they more than it needs */
		a->d.length = rnd(2) ? a->d.length + 3*Hbsize : a->d.length / 3;
		hiupdate(f, a);
		break;
	case 11:	/* another's blocks */
	case 12:
		hiextload(f, a);
		hiextload(f, b);
		a->ext[rnd(a->next)] = b->ext[rnd(b->next)];
		a->extdirty = 0;
		hiupdate(f, a);
		break;
	case 13:	/* blocks there aren't */
		hiextload(f, a);
		a->ext[rnd(a->next)].start = rnd(2) ? nblock + rnd(100) : rnd(f->dstart);
		a->extdirty = 0;
		hiupdate(f, a);
		break;
	case 14:	/* an extent block that isn't, or is another's */
		hiextload(f, b);
		a->d.extblk = b->nxblk > 0 && rnd(2) ? b->xblk[0] : b->ext[0].start;
		hiupdate(f, a);
		break;
	case 15:	/* the list of extents running on into what's past its end */
		hiextload(f, a);
		if(a->nxblk > 0){
			Buf *eb = hmread(f, a->xblk[a->nxblk-1], Kext);
			hp64(eb->data, a->xblk[0]);
			hmdirty(f, eb, Kext);
		}
		break;
	case 16:	/* a block in use said to be free */
		hiextload(f, b);
		hbfree(f, b->ext[0].start, 1);
		break;
	case 17:	/* and one free said not to be */
		if(f->sb.nfree > 10)
			hballoc(f, rnd(nblock), 3, &got);
		break;
	case 18:	/* in the list of those removed while open, and not */
		f->sb.orphan = a->d.ino;
		f->sbdirty = 1;
		if(rnd(2)){
			a->d.flags |= Forphan;
			hiupdate(f, a);
		}
		break;
	case 19:	/* a directory of no blocks, not inline */
		if(dp->d.ino == Iroot)
			break;
		dp->d.flags &= ~Finline;
		memset(dp->d.map, 0, Hinline);
		dp->d.length = 0;
		dp->extdirty = -1;
		hiupdate(f, dp);
		break;
	case 20:	/* a directory's last record short of its block's end, by too little for another */
		dq = (hiput(f, dq), someinode(f, 1, 1));
		if(dq == nil)
			break;
		x = hbmap(f, dq, rnd(dq->d.length / Hbsize));
		{
			Buf *eb = hmread(f, x, Kdir);
			int rl, last = 0, o;

			for(o = 0; o < Hcontents; o += rl){
				hdirrec(eb->data + o, Hcontents - o, &e, &rl);
				last = o;
			}
			rl = hg16(eb->data + last + 8);
			if(rl - (e.ino != 0 ? hrecsize(e.namelen) : Hdirhdr) >= 8)
				hp16(eb->data + last + 8, rl - (rnd(2) ? 4 : 8));
			hmdirty(f, eb, Kdir);
		}
		break;
	case 22:	/* a file in two directories, neither its parent */
		if(a->d.parent != dp->d.ino && a->d.parent != dq->d.ino && dp != dq){
			x = a->d.parent;
			hdiradd(f, dp, "one", 3, a->d.ino, Tfile);
			hdiradd(f, dq, "other", 5, a->d.ino, Tfile);
			unname(f, a, x);
		}
		break;
	case 21:	/* an extent past where they end */
		hiextload(f, a);
		if(a->next < Hnext-1){
			ext.start = f->dstart + rnd(nblock - f->dstart - 10);
			ext.len = 1 + rnd(5);
			hextpack(a->d.map + a->next*8, &ext);
			hiupdate(f, a);
		}
		break;
	}
out:
	if(a != nil && b != nil && dp != nil && dq != nil)
		htxend(f);
	hiput(f, a);
	hiput(f, b);
	hiput(f, dp);
	hiput(f, dq);
	hunmount(f);
}

/* A file of as many extents as the room allows, spilling into extent blocks, for mending to find. */
static void
scatter(void)
{
	Hinode *dp, *one, *two;
	u64 n;

	if(waserror())
		fail("scatter: %s", herrstr());
	dp = get(0);
	one = hcreate(fs, dp, "scatter1", 0644, 0);
	two = hcreate(fs, dp, "scatter2", 0644, 0);
	for(n = 0; n < 700 && fs->sb.nfree > 100; n++){
		memset(buf, n, Hbsize);
		hwrite(fs, one, buf, Hbsize, n*Hbsize);
		hwrite(fs, two, buf, Hbsize, n*Hbsize);
	}
	if(one->nxblk == 0)
		fail("scatter: %d extents", one->next);
	hiput(fs, one);
	hiput(fs, two);
	hiput(fs, dp);
	poperror();
}

/*
 * The file system damaged, in ways and places at random, and mended:
 * hearthck then finds nothing wrong, it mounts, everything in it can be
 * read, and it works. Damage that a check sum shows (every other round
 * has only that) costs no file but those whose own inode it hit.
 */
static void
mending(int rounds)
{
	static int hit[Nnode];
	uchar *good, *m2, *p;
	u64 *metab, *inob, special[8];
	int nmeta, nino, nspecial, round, k, n, left, i, sealed, why, nmended;
	Hinode *ip, *dp;
	Bdev *d2;
	Hfs *f2;
	u64 no, x;
	u32 slot;

	phase = "mending";
	scatter();
	remount(1);
	good = malloc(nblock * Hbsize);
	m2 = malloc(nblock * Hbsize);
	metab = malloc(nblock * sizeof metab[0]);
	inob = malloc(nblock * sizeof inob[0]);
	if(good == nil || m2 == nil || metab == nil || inob == nil)
		fail("no memory");
	hsync(fs);
	nino = 0;
	for(x = 0; x < fs->inotab.nblk; x++)
		inob[nino++] = hbmap(fs, &fs->inotab, x);
	nspecial = 0;
	for(i = 0; i < fs->inotab.nxblk && nspecial < 8; i++)
		special[nspecial++] = fs->inotab.xblk[i];
	for(i = 0; i < fs->imapf->nxblk && nspecial < 8; i++)
		special[nspecial++] = fs->imapf->xblk[i];
	hunmount(fs);
	memmove(good, mem, nblock * Hbsize);
	nmeta = 0;
	for(no = 2 + hjournallen(nblock); no < nblock-1; no++){
		if(!hsealed(good + no*Hbsize, no, Kdir) && !hsealed(good + no*Hbsize, no, Kbitmap) &&
		   !hsealed(good + no*Hbsize, no, Kext))
			continue;
		for(i = 0; i < nspecial && special[i] != no; i++)
			;
		if(i == nspecial)
			metab[nmeta++] = no;
	}
	nmended = 0;
	for(step = round = 0; round < rounds; step = ++round){
		memmove(m2, good, nblock * Hbsize);
		sealed = round & 1;
		wrongino = 0;
		for(k = 1 + rnd(6); k > 0; k--){
			why = rnd(sealed ? 9 : 3);
			/* the inode table's first block has the special files': only the root's and lost and found's are hit there */
			no = inob[rnd(nino)];
			slot = rnd(Hinoperblk);
			if(no == inob[0])
				slot = rnd(4) ? Ifirst-1 : rnd(2) ? Iroot : Ilost;
			p = m2 + no*Hbsize + slot*Hinosize;
			switch(why){
			case 0:		/* a byte of an inode */
				p[rnd(Hinosize)] ^= 1 << rnd(8);
				break;
			case 1: case 2:	/* of a directory's block, a bitmap's... */
				x = metab[rnd(nmeta)];
				if(!sealed && hsealed(good + x*Hbsize, x, Kext))
					break;		/* a file's, whose tail it would cost */
				for(n = 1 + rnd(20); n > 0; n--)
					m2[x*Hbsize + rnd(Hbsize)] ^= 1 << rnd(8);
				break;
			case 3:		/* an inode, its CRC right */
				p[rnd(252)] ^= 1 << rnd(8);
				recrc(p);
				break;
			case 4:		/* the same, its extents most of all */
				p[88 + rnd(Hinline)] ^= 1 << rnd(8);
				recrc(p);
				break;
			case 5:		/* the extents of another */
				memmove(p + 88, m2 + inob[rnd(nino)]*Hbsize + slot*Hinosize + 88, 8*(1 + rnd(Hnext)));
				recrc(p);
				break;
			case 6:		/* a block, its trailer right */
				x = metab[rnd(nmeta)];
				for(n = 1 + rnd(3); n > 0; n--)
					m2[x*Hbsize + rnd(Hcontents)] ^= 1 << rnd(8);
				reseal(m2, x);
				break;
			case 7:		/* the superblock's counts; or block 1 torn */
				if(rnd(2)){
					hp64(m2 + Hbsize + 104, rnd(nblock));
					hp64(m2 + Hbsize + 112, rnd(1000));
					hp64(m2 + Hbsize + 152, rnd(3) ? rnd(100) : 0);
					reseal(m2, 1);
				}else
					m2[Hbsize + 600] ^= 0xFF;
				break;
			case 8:		/* a directory in a ring: its parent its child, or anything */
				hp64(p + 40, rnd(nino * Hinoperblk));
				recrc(p);
				break;
			}
		}
		for(i = 0; i < Nnode; i++){
			x = inob[node[i].ino / Hinoperblk]*Hbsize + (node[i].ino % Hinoperblk)*Hinosize;
			hit[i] = memcmp(m2 + x, good + x, Hinosize) != 0;
		}
		/* or made wrong first, by one thing or a few, and not damaged besides */
		if(sealed && rnd(4)){
			memmove(m2, good, nblock * Hbsize);
			hostquiet = getenv("LOUD") == nil;
			wrongino = 0;
			nwrong = rnd(3) ? 1 : 4;
			for(k = nwrong; k > 0; k--){
				d2 = bdevmem(m2, nblock);
				if(waserror()){
					/* what was wrong already was in the way */
					bcrash(d2);
					d2->held = 0;
				}else{
					wrong(d2, rnd(23));
					poperror();
				}
				hnerrlab = 0;
				bdevclose(d2);
			}
			hostquiet = 0;
		}
		d2 = bdevmem(m2, nblock);
		hostquiet = getenv("LOUD") == nil;
		n = hfix(d2, 0, &left);
		if(left != 0){
			hostquiet = 0;
			hcheck(d2, 1);
			fail("%d problems, %d left", n, left);
		}
		nmended += n != 0;
		if(d2->held != 0 || hnerrlab != 0)
			fail("mending left %d blocks held, %d error labels", d2->held, hnerrlab);
		if(waserror())
			fail("mended: %s", herrstr());
		f2 = hmount(d2, 0);
		readall(f2, Iroot, 0);
		if(!sealed)
			for(i = 0; i < Nnode; i++){
				if(!node[i].used || node[i].isdir)
					continue;
				x = inob[node[i].ino / Hinoperblk];
				if(hit[i])
					continue;
				ip = higet(f2, node[i].ino);
				if(ip->d.length != node[i].len)
					fail("%s: length %llu, was %llu", node[i].name, ip->d.length, node[i].len);
				for(x = 0; x < node[i].len; x += Maxwrite){
					n = node[i].len - x < Maxwrite ? node[i].len - x : Maxwrite;
					if(hread(f2, ip, buf, n, x) != n || memcmp(buf, node[i].data + x, n) != 0)
						fail("%s changed by mending", node[i].name);
				}
				hiput(f2, ip);
			}
		if(wrongino != 0 && nwrong == 1){
			ip = higet(f2, wrongino);
			if(ip->d.parent != wrongparent)
				fail("inode %llu moved from %llu to %llu", wrongino, wrongparent, ip->d.parent);
			hiput(f2, ip);
		}
		/* and it works */
		dp = higet(f2, Iroot);
		ip = hcreate(f2, dp, "after-mending", 0644, 0);
		hwrite(f2, ip, buf, 3 * Hbsize, 0);
		hiput(f2, ip);
		hremove(f2, dp, "after-mending");
		hiput(f2, dp);
		hunmount(f2);
		poperror();
		n = hcheck(d2, 0);
		hostquiet = 0;
		if(n != 0){
			hcheck(d2, 1);
			fail("mended, then used: %d problems", n);
		}
		bdevclose(d2);
	}
	if(nmended < rounds / 2)
		fail("only %d of %d damaged", nmended, rounds);
	printf("hearthtest: %d of %d damaged file systems mended\n", nmended, rounds);
	/* a file removed while open whose blocks can't be freed (their bits are clear): the mount fails at it, -f mends it */
	for(i = 0; i < 3; i++){
		memmove(m2, good, nblock * Hbsize);
		d2 = bdevmem(m2, nblock);
		if(waserror())
			fail("orphan to mend: %s", herrstr());
		f2 = hmount(d2, 0);
		dp = higet(f2, Iroot);
		ip = hcreate(f2, dp, "doomed", 0644, 0);
		hwrite(f2, ip, buf, 5*Hbsize, 0);
		x = ip->d.ino;
		hremove(f2, dp, "doomed");
		if(i == 0)
			hbfree(f2, hbmap(f2, ip, 2), 1);
		else if(i == 1){
			ip->ext[0].start = nblock + 5;
			ip->extdirty = 0;
			hiupdate(f2, ip);
		}			/* and one there's nothing wrong with, but something else is */
		hiput(f2, dp);
		hhalt(f2);
		if(i == 2){
			memset(m2 + inob[1]*Hbsize, 0xFF, 8);
			hp64(m2 + Hbsize + 104, 1);
			reseal(m2, 1);
		}
		hiput(f2, ip);
		hunmount(f2);
		poperror();
		bcrash(d2);
		hostquiet = getenv("LOUD") == nil;
		n = hfix(d2, 0, &left);
		hostquiet = 0;
		if(n == 0 || left != 0)
			fail("orphan to mend %d: %d problems, %d left", i, n, left);
		if(waserror())
			fail("orphan to mend: %s", herrstr());
		f2 = hmount(d2, 0);
		if(f2->broken || f2->sb.orphan != 0 || hbmapget(f2, Iimap, x))
			fail("orphan to mend %d: broken %d, the list begins %llu, its inode %s", i, f2->broken, f2->sb.orphan,
				hbmapget(f2, Iimap, x) ? "in use" : "free");
		hunmount(f2);
		poperror();
		bdevclose(d2);
	}
	free(good);
	free(m2);
	free(metab);
	free(inob);
	mount();
	dp = get(0);
	hremove(fs, dp, "scatter1");
	hremove(fs, dp, "scatter2");
	hiput(fs, dp);
	remount(1);
}

/* Blocks the inode table and the root directory have, extent blocks too. */
static u64
held(void)
{
	Hinode *dp;
	u64 n;

	hiextload(fs, &fs->inotab);
	dp = get(0);
	hiextload(fs, dp);
	n = fs->inotab.nblk + fs->inotab.nxblk + dp->nblk + dp->nxblk;
	hiput(fs, dp);
	return n;
}

/*
 * A file of two extents, the second looked at last, cut to the first, and
 * grown into blocks that join the first and then a new second: which
 * doesn't begin where the old one did.
 */
static void
regrow(void)
{
	Hinode *dp, *x, *y, *w;
	u64 x0;

	remount(1);
	if(waserror())
		fail("regrow: %s", herrstr());
	dp = get(0);
	x = hcreate(fs, dp, "x", 0644, 0);
	y = hcreate(fs, dp, "y", 0644, 0);
	w = hcreate(fs, dp, "w", 0644, 0);
	memset(buf, 'x', 4*Hbsize);
	hwrite(fs, x, buf, Hbsize, 0);
	hwrite(fs, y, buf, Hbsize, 0);
	hwrite(fs, x, buf, Hbsize, Hbsize);
	x0 = hbmap(fs, x, 0);
	if(hbmap(fs, y, 0) != x0+1 || hbmap(fs, x, 1) != x0+2)
		fail("regrow: the blocks aren't where they should be");
	htrunc(fs, y, 0);
	hsync(fs);
	hcheckpoint(fs);
	hread(fs, x, buf, 1, Hbsize);
	htrunc(fs, x, Hbsize);
	hsync(fs);
	hcheckpoint(fs);
	fs->bgoal = x0+2;
	hwrite(fs, w, buf, Hbsize, 0);
	if(hbmap(fs, w, 0) != x0+2)
		fail("regrow: the block after isn't taken");
	memset(buf, 'a', Hbsize);
	memset(buf + Hbsize, 'b', Hbsize);
	hwrite(fs, x, buf, 2*Hbsize, Hbsize);
	if(x->next != 2 || x->ext[0].len != 2)
		fail("regrow: %d extents, the first of %u", x->next, x->ext[0].len);
	if(hbmap(fs, x, 1) != x0+1 || hbmap(fs, x, 2) != x->ext[1].start)
		fail("regrow: block 1 is %llu, not %llu", hbmap(fs, x, 1), x0+1);
	bsync(dev);
	if(mem[(x0+1)*Hbsize] != 'a' || mem[x->ext[1].start*Hbsize] != 'b')
		fail("regrow: written to the wrong blocks");
	hremove(fs, dp, "x");
	hremove(fs, dp, "y");
	hremove(fs, dp, "w");
	hiput(fs, x);
	hiput(fs, y);
	hiput(fs, w);
	hiput(fs, dp);
	poperror();
	clean("regrow");
	remount(1);
}

/* Many small files, every other removed, then one large file: many extents. */
static void
fragment(void)
{
	Hinode *dp, *ip;
	Hinode *volatile fp;
	char name[16];
	u64 free0, i, n, len, kept;
	long r;

	remount(1);
	free0 = fs->sb.nfree + held();
	dp = get(0);
	/* a block each until the disk is full */
	for(n = 0; ; n++){
		snprint(name, sizeof name, "frag%llu", n);
		fp = nil;
		if(waserror()){
			strcpy(err, herrstr());
			expect("filling", Efull, nil);
			if(fp != nil){
				hiput(fs, fp);
				n++;
			}
			break;
		}
		fp = hcreate(fs, dp, name, 0644, 0);
		hwrite(fs, fp, buf, Hbsize, 0);
		poperror();
		hiput(fs, fp);
	}
	clean("filling");
	if(fs->sb.nfree != 0)
		fail("full with %llu blocks free", fs->sb.nfree);
	hiput(fs, dp);
	remount(1);		/* hearthck of it */
	dp = get(0);
	if(waserror())
		fail("fragment: %s", herrstr());
	for(i = 0; i < n; i += 2){
		snprint(name, sizeof name, "frag%llu", i);
		hremove(fs, dp, name);
	}
	ip = hcreate(fs, dp, "big", 0644, 0);
	len = (fs->sb.nfree - 8) * Hbsize;
	for(i = 0; i < len; i += Hbsize){
		memset(buf, (int)(i / Hbsize), Hbsize);
		hwrite(fs, ip, buf, Hbsize, i);
	}
	if(ip->next <= Hnext || ip->nxblk == 0)
		fail("fragment: %d extents in %d blocks", ip->next, ip->nxblk);
	print("hearthtest: a file of %d extents, %d extent blocks\n", ip->next, ip->nxblk);
	hiput(fs, ip);
	poperror();
	hiput(fs, dp);
	remount(1);
	dp = get(0);
	ip = higet(fs, hlookup(fs, dp, "big", 3));
	for(i = 0; i < len; i += Hbsize){
		r = hread(fs, ip, buf, Hbsize, i);
		if(r != Hbsize || buf[0] != (uchar)(i / Hbsize) || buf[Hbsize-1] != (uchar)(i / Hbsize))
			fail("fragment: block %llu of big", i / Hbsize);
	}
	htrunc(fs, ip, len / 3);
	/* grown again into other blocks than it had, with where the last one read was in the middle of it */
	for(i = 1; i < n/2; i += 2){
		snprint(name, sizeof name, "frag%llu", i);
		hremove(fs, dp, name);
	}
	hsync(fs);
	hcheckpoint(fs);
	hread(fs, ip, buf, 1, (ip->d.length - 1));
	htrunc(fs, ip, 30 * Hbsize);
	for(i = 30 * Hbsize; i < len / 2; i += 3*Hbsize){
		memset(buf, (int)(i / Hbsize) + 77, 3*Hbsize);
		hwrite(fs, ip, buf, 3*Hbsize, i);
		if(i / Hbsize % 50 == 0){
			hread(fs, ip, buf, 1, 35 * Hbsize);
			if(buf[0] != (uchar)(33 + 77))
				fail("fragment: block 35 of big, grown again");
		}
	}
	for(i = 30 * Hbsize; i + 3*Hbsize <= len / 2; i += 3*Hbsize){
		hread(fs, ip, buf, 3*Hbsize, i);
		if(buf[0] != (uchar)(i / Hbsize + 77) || buf[3*Hbsize - 1] != (uchar)(i / Hbsize + 77))
			fail("fragment: block %llu of big, grown again", i / Hbsize);
		/* from the end back: the hint is no use, or wrong */
		hread(fs, ip, buf, 1, len/2 - 1 - (i - 30*Hbsize));
	}
	htrunc(fs, ip, 25 * Hbsize);
	for(i = 25; i < 60; i++){
		memset(buf, (int)i + 99, Hbsize);
		hwrite(fs, ip, buf, Hbsize, i * Hbsize);
	}
	for(i = 25; i < 60; i++){
		hread(fs, ip, buf, Hbsize, i * Hbsize);
		if(buf[0] != (uchar)(i + 99))
			fail("fragment: block %llu of big, grown a third time", i);
	}
	hiput(fs, ip);
	hiput(fs, dp);
	remount(1);
	dp = get(0);
	hremove(fs, dp, "big");
	for(i = (n/2) | 1; i < n; i += 2){
		snprint(name, sizeof name, "frag%llu", i);
		hremove(fs, dp, name);
	}
	hiput(fs, dp);
	remount(1);
	/* the inode table and the directory don't shrink: the rest is free again */
	kept = held();
	if(fs->sb.nfree + kept != free0)
		fail("fragment: %llu blocks free and %llu kept, %llu before", fs->sb.nfree, kept, free0);
}

static void
names(void)
{
	char name[Hnamesz], got[Hnamesz];
	u32 id[300];
	int i;

	if(waserror())
		fail("names: %s", herrstr());
	for(i = 0; i < 300; i++){
		snprint(name, sizeof name, "user%d", i);
		id[i] = hnameid(fs, name);
	}
	if(hnameid(fs, "torch") != 0)
		fail("torch isn't name 0");
	poperror();
	remount(1);
	for(i = 0; i < 300; i++){
		snprint(name, sizeof name, "user%d", i);
		hnameof(fs, id[i], got);
		if(strcmp(name, got) != 0 || hnameid(fs, name) != id[i])
			fail("name %u is '%s', not %s", id[i], got, name);
	}
	clean("names");
}

static void
basics(void)
{
	uchar uuid[16];
	Hinode *dp, *ip;
	int i;
	char *bad[] = { "", ".", "..", "a/b", "tab\there", nil };
	char longname[300];

	if(crc32c(0, "123456789", 9) != 0xE3069283)
		fail("crc32c is %08x", crc32c(0, "123456789", 9));
	if(crc32c(crc32c(0, "1234", 4), "56789", 5) != 0xE3069283)
		fail("crc32c in two parts");

	memset(uuid, 7, sizeof uuid);
	if(!waserror()){
		hformat(dev, Hminblocks-1, "x", uuid);
		fail("a file system smaller than the smallest");
	}
	hformat(dev, nblock, "test", uuid);
	check("hformat");
	mount();
	if(fs->unclean)
		fail("a new file system unclean");
	/* mounted, so not clean: another mount says so (nothing to replay yet) */
	if(waserror())
		fail("mount: %s", herrstr());
	{
		Hfs *f2 = hmount(dev, 1);
		if(!f2->unclean)
			fail("mounted, but the superblock says clean");
		hunmount(f2);
	}
	poperror();
	node[0].used = 1;
	node[0].isdir = 1;
	node[0].ino = Iroot;
	dp = get(0);
	for(i = 0; bad[i] != nil; i++){
		if(!waserror()){
			hcreate(fs, dp, bad[i], 0644, 0);
			fail("made a file called '%s'", bad[i]);
		}
		strcpy(err, herrstr());
		expect("a bad name", Ebadname, nil);
	}
	memset(longname, 'x', 256);
	longname[256] = 0;
	if(!waserror()){
		hcreate(fs, dp, longname, 0644, 0);
		fail("made a file of a 256-byte name");
	}
	strcpy(err, herrstr());
	expect("a long name", Etoolong, nil);
	longname[255] = 0;
	if(waserror())
		fail("a 255-byte name: %s", herrstr());
	ip = hcreate(fs, dp, longname, 0644, 0);
	if(!waserror()){
		hwrite(fs, dp, "x", 1, 0);
		fail("wrote a directory");
	}
	hiput(fs, ip);
	hremove(fs, dp, longname);
	poperror();
	hiput(fs, dp);
	clean("basics");

	/* with a commit in the journal, a mount read only can't replay it, so refuses */
	hsync(fs);
	if(fs->ncommit == 0)
		fail("a sync committed nothing");
	if(!waserror()){
		hunmount(hmount(dev, 1));
		fail("mounted read only with the journal to replay");
	}
	if(strstr(herrstr(), "replayed") == nil)
		fail("read only with the journal to replay: '%s'", herrstr());
	clean("basics");
}

/*
 * Crashes. A round is operations on a file system just mounted, every
 * write the disk takes logged, the bsyncs' writes in a random order (a
 * disk promises none); a commit comes when the transaction is large (or
 * a sync), and after each the model is kept. Then for crash points K
 * through the log: the disk as the round began with only the first K
 * writes, mounted (the journal replayed; sometimes that cut short by a
 * crash of its own, then again), hearthck, and the tree compared. It
 * must be the model as of the last commit whose commit block is among
 * those K writes, every name, type and length; and each block of each
 * file what it held then or what that file held later in the next
 * transaction (data goes home before the commit that points at it, so
 * it may be newer, never another file's or nobody's).
 */
enum {
	Ncrashblk	= 1024,
	Maxsnap		= 128,
	Maxver		= 256,
};

typedef struct Snap Snap;
struct Snap {
	Node	node[Nnode];
	u64	seq;		/* the commit's */
	long	cwrite;		/* its commit block's place in the log, -1 for the round's start */
};

typedef struct Ver Ver;
struct Ver {
	u64	id;
	int	epoch;		/* the transaction it's in: after snapshot epoch-1 */
	u64	len;
	uchar	*data;
};

static Snap	*snaps[Maxsnap];
static int	nsnap;
static Ver	vers[Maxver];
static int	nver;
static long	ncrash, nreplay, ntears;
static void	crashpoints(uchar *base, uchar *m2);

static uchar*
dup(uchar *p, u64 n)
{
	uchar *d;

	d = malloc(n ? n : 1);
	if(d == nil)
		fail("no memory");
	memmove(d, p, n);
	return d;
}

static void
logwrite(Bdev *d, uvlong no, uchar *data)
{
	USED(d);
	if(nwlog == maxwlog){
		maxwlog = maxwlog ? maxwlog*2 : 1024;
		wlog = realloc(wlog, maxwlog * sizeof wlog[0]);
		if(wlog == nil)
			fail("no memory");
	}
	wlog[nwlog].no = no;
	wlog[nwlog].data = dup(data, Hbsize);
	nwlog++;
}

static u64
shuffle(u64 n)
{
	return rnd(n);
}

/* What file f holds now, which a block of it may hold after a crash. */
static void
keepver(int f)
{
	Ver *v;

	if(nver == Maxver)
		return;		/* the round ends at the next commit */
	v = &vers[nver++];
	v->id = node[f].id;
	v->epoch = nsnap;
	v->len = node[f].len;
	v->data = dup(node[f].data, node[f].len);
}

static void
takesnap(u64 seq)
{
	Snap *s;
	int i;

	if(nsnap == Maxsnap)
		fail("crash: more than %d commits in a round", Maxsnap);
	s = malloc(sizeof *s);
	if(s == nil)
		fail("no memory");
	memmove(s->node, node, sizeof node);
	for(i = 0; i < Nnode; i++)
		if(node[i].used && !node[i].isdir)
			s->node[i].data = dup(node[i].data, node[i].len);
	s->seq = seq;
	s->cwrite = -1;
	snaps[nsnap++] = s;
}

static void
endround(void)
{
	int i, k;

	for(k = 0; k < nsnap; k++){
		for(i = 0; i < Nnode; i++)
			if(snaps[k]->node[i].used && !snaps[k]->node[i].isdir)
				free(snaps[k]->node[i].data);
		free(snaps[k]);
	}
	nsnap = 0;
	for(i = 0; i < nver; i++)
		free(vers[i].data);
	nver = 0;
	for(i = 0; i < nwlog; i++)
		free(wlog[i].data);
	nwlog = 0;
}

static int
snapfind(Snap *s, int parent, char *name)
{
	int i;

	for(i = 0; i < Nnode; i++)
		if(s->node[i].used && s->node[i].parent == parent && i != parent && strcmp(s->node[i].name, name) == 0)
			return i;
	return -1;
}

/* Does block b (n bytes) of p, len bytes long and zero past them, have buf? */
static int
sameblk(uchar *buf, u64 n, u64 b, uchar *p, u64 len)
{
	u64 i, at;

	for(i = 0; i < n; i++){
		at = b*Hbsize + i;
		if(buf[i] != (at < len ? p[at] : 0))
			return 0;
	}
	return 1;
}

static void
ckfile(Hfs *f, Snap *s, Snap *next, int epoch, int k, u64 ino, long K)
{
	Hinode *ip;
	Node *n;
	u64 b, len;
	int i, ok;

	n = &s->node[k];
	ip = higet(f, ino);
	if(ip->d.length != n->len)
		fail("crash at %ld: %s: length %llu, should be %llu", K, n->name, ip->d.length, n->len);
	for(b = 0; b*Hbsize < n->len; b++){
		len = n->len - b*Hbsize;
		if(len > Hbsize)
			len = Hbsize;
		if(hread(f, ip, buf, len, b*Hbsize) != (long)len)
			fail("crash at %ld: %s: short read", K, n->name);
		ok = sameblk(buf, len, b, n->data, n->len);
		if(!ok && next != nil)
			for(i = 0; i < Nnode && !ok; i++)
				if(next->node[i].used && next->node[i].id == n->id)
					ok = sameblk(buf, len, b, next->node[i].data, next->node[i].len);
		for(i = 0; i < nver && !ok; i++)
			if(vers[i].id == n->id && vers[i].epoch == epoch)
				ok = sameblk(buf, len, b, vers[i].data, vers[i].len);
		if(!ok)
			fail("crash at %ld: %s (id %llu): block %llu is neither old nor new", K, n->name, n->id, b);
	}
	/* grown past a last block a later write may have filled: zeros, not that */
	len = n->len % Hbsize;
	if(len != 0 && len < Hbsize - 10 && (ip->d.flags & Finline) == 0){
		hwrite(f, ip, "!", 1, n->len + 9);
		if(hread(f, ip, buf, 10, n->len) != 10 || memcmp(buf, "\0\0\0\0\0\0\0\0\0!", 10) != 0)
			fail("crash at %ld: %s grown, and the old last block shows what was past its end", K, n->name);
	}
	hiput(f, ip);
}

static void
ckdir(Hfs *f, Snap *s, Snap *next, int epoch, int d, u64 ino, long K)
{
	Hinode *dp;
	Hdirent e;
	u64 off;
	int n, want, i, k;

	dp = higet(f, ino);
	n = 0;
	off = 0;
	while(hdirnext(f, dp, &off, &e)){
		k = snapfind(s, d, e.name);
		if(k < 0)
			fail("crash at %ld (as of commit %d of %d, %ld writes): directory %llu has %s, which it shouldn't",
				K, epoch-1, nsnap-1, nwlog, dp->d.ino, e.name);
		if((e.type == Tdir) != s->node[k].isdir)
			fail("crash at %ld: %s is the wrong type", K, e.name);
		if(s->node[k].isdir)
			ckdir(f, s, next, epoch, k, e.ino, K);
		else
			ckfile(f, s, next, epoch, k, e.ino, K);
		n++;
	}
	want = 0;
	for(i = 0; i < Nnode; i++)
		if(i != d && s->node[i].used && s->node[i].parent == d)
			want++;
	if(n != want)
		fail("crash at %ld: directory %llu: %d entries, should be %d", K, dp->d.ino, n, want);
	hiput(f, dp);
}

/* The disk after the first K writes of the round, crashed then mounted. */
static void
crashat(uchar *base, uchar *m2, long K)
{
	Bdev *d2;
	Hfs *f;
	Snap *s, *next;
	long i;
	int j, n;

	memmove(m2, base, Ncrashblk * Hbsize);
	for(i = 0; i < K; i++)
		memmove(m2 + wlog[i].no*Hbsize, wlog[i].data, Hbsize);
	/* the write under way done in part, unless it's file data, which needn't be all old or all new */
	if(K < nwlog && rnd(2) && ismeta(wlog[K].data, wlog[K].no)){
		tear(m2, wlog[K].no, wlog[K].data);
		ntears++;
		if(memcmp(m2 + wlog[K].no*Hbsize, wlog[K].data, Hbsize) == 0)
			K++;
	}
	for(j = 0; j+1 < nsnap && snaps[j+1]->cwrite < K; j++)
		;
	s = snaps[j];
	next = j+1 < nsnap ? snaps[j+1] : nil;
	d2 = bdevmem(m2, Ncrashblk);
	if(waserror())
		fail("crash at %ld: %s", K, herrstr());
	if(rnd(4) == 0){
		/* the replay itself stopped part way */
		d2->wlimit = 1 + rnd(40);
		f = hmount(d2, 0);
		f->rdonly = 1;		/* let it go, writing nothing more */
		hunmount(f);
		bcrash(d2);
		d2->wlimit = 0;
		nreplay++;
	}
	f = hmount(d2, 0);
	ckdir(f, s, next, j+1, 0, Iroot, K);
	hunmount(f);
	poperror();
	if(d2->held != 0)
		fail("crash at %ld: %d blocks held", K, d2->held);
	n = hcheck(d2, 0);
	if(n != 0)
		fail("crash at %ld (after commit %d of %d): hearthck found %d problems", K, j, nsnap-1, n);
	bdevclose(d2);
	ncrash++;
}

static u64
total(void)
{
	u64 t;
	int i;

	t = 0;
	for(i = 0; i < Nnode; i++)
		if(node[i].used)
			t += node[i].len;
	return t;
}

static void
crashround(uchar *base, uchar *m2)
{
	u64 ncommit;
	int i, nops;

	remount(1);
	memmove(base, mem, Ncrashblk * Hbsize);
	takesnap(0);
	dev->logwrite = logwrite;
	dev->shuffle = shuffle;
	nops = 1 + rnd(60);
	for(i = 0; i < nops; i++){
		hosttime += 1000;
		ncommit = fs->ncommit;
		switch(total() > Ncrashblk*Hbsize/6 ? 4 + rnd(2) : rnd(10)){
		case 0: case 1: case 2: opcreate(); break;
		case 3: case 6: case 7: opwrite(); break;
		case 4: optrunc(); break;
		case 5: opremove(); break;
		case 8: oprename(); break;
		case 9:
			if(waserror())
				fail("sync: %s", herrstr());
			hsync(fs);
			poperror();
			break;
		}
		if(fs->broken)
			fail("crash: broken: %s", err);
		if(fs->ncommit > ncommit + 1)
			fail("crash: two commits in one operation");
		if(fs->ncommit != ncommit)
			takesnap(fs->seq - 1);
		if(nver == Maxver)
			break;
	}
	if(waserror())
		fail("sync: %s", herrstr());
	ncommit = fs->ncommit;
	hsync(fs);
	poperror();
	if(fs->ncommit != ncommit)
		takesnap(fs->seq - 1);
	dev->logwrite = nil;
	dev->shuffle = nil;
	crashpoints(base, m2);
	endround();
}

static int
mnew(int parent, char *name, int isdir, u64 ino)
{
	int i;

	for(i = 0; i < Nnode && node[i].used; i++)
		;
	if(i == Nnode)
		fail("crash: no room in the model");
	memset(&node[i], 0, sizeof node[i]);
	node[i].used = 1;
	node[i].isdir = isdir;
	node[i].parent = parent;
	strcpy(node[i].name, name);
	node[i].ino = ino;
	node[i].id = nextid++;
	return i;
}

/* the crash points: the start, the end, each side of each commit block, a few others */
static void
crashpoints(uchar *base, uchar *m2)
{
	long k, K;
	int i, j;

	for(j = 1; j < nsnap; j++){
		for(k = nwlog-1; k >= 0; k--)
			if(wlog[k].no >= fs->sb.jstart && wlog[k].no < fs->dstart &&
			   hsealed(wlog[k].data, wlog[k].no, Kjcommit) && hg64(wlog[k].data) == snaps[j]->seq)
				break;
		if(k < 0)
			fail("crash: commit %llu isn't in the log", snaps[j]->seq);
		snaps[j]->cwrite = k;
	}
	crashat(base, m2, 0);
	crashat(base, m2, nwlog);
	for(j = 1; j < nsnap; j++){
		crashat(base, m2, snaps[j]->cwrite);
		crashat(base, m2, snaps[j]->cwrite + 1);
	}
	for(i = 0; i < 12 && nwlog > 0; i++){
		K = rnd(nwlog + 1);
		crashat(base, m2, K);
	}
	for(k = 0; k < nwlog; k++)
		if(wlog[k].no == 1)
			crashat(base, m2, k);	/* the superblock's, going home */
}

static void
csync(void)
{
	if(waserror())
		fail("sync: %s", herrstr());
	hsync(fs);
	poperror();
	takesnap(fs->seq - 1);
}

/*
 * A freed block that's in the journal, had again before a checkpoint:
 * a directory gets a block (journaled), is removed (the block freed),
 * and a new file's search for a block begins at it. If the file got it,
 * a replay would write the directory's old copy over the file's data.
 */
static void
revokeround(uchar *base, uchar *m2)
{
	Hinode *dp, *sub, *ip;
	char name[32];
	u64 x, got, nck;
	int d, i, f;
	int kids[8];

	remount(1);
	memmove(base, mem, Ncrashblk * Hbsize);
	takesnap(0);
	dev->logwrite = logwrite;
	fs->txmax = ~0ULL;	/* commits only at the syncs, each one kept */
	if(waserror())
		fail("revoke: %s", herrstr());
	dp = get(0);
	snprint(name, sizeof name, "revoked%llu", nextid);
	sub = hcreate(fs, dp, name, DMDIR|0755, 0);
	d = mnew(0, name, 1, sub->d.ino);
	for(i = 0; i < 8; i++){
		snprint(name, sizeof node[0].name, "f%d-quite-long-x", i);	/* 15 bytes: 8 won't fit inline */
		ip = hcreate(fs, sub, name, 0644, 0);
		kids[i] = mnew(d, name, 0, ip->d.ino);
		hiput(fs, ip);
	}
	if(sub->d.flags & Finline)
		fail("revoke: the directory is still inline");
	x = hbmap(fs, sub, 0);
	csync();
	for(i = 0; i < 8; i++){
		hremove(fs, sub, node[kids[i]].name);
		memset(&node[kids[i]], 0, sizeof node[kids[i]]);
	}
	hiput(fs, sub);
	hremove(fs, dp, node[d].name);
	memset(&node[d], 0, sizeof node[d]);
	csync();
	nck = fs->ncheckpoint;
	if(hbmapget(fs, Ibmap, x))
		fail("revoke: block %llu not freed", x);
	fs->bgoal = x;		/* where the next file's first block is looked for */
	snprint(name, sizeof name, "after%llu", nextid);
	ip = hcreate(fs, dp, name, 0644, 0);
	f = mnew(0, name, 0, ip->d.ino);
	memset(buf, 'F', Hbsize);
	hwrite(fs, ip, buf, Hbsize, 0);
	modelwrite(&node[f], buf, Hbsize, 0);
	got = hbmap(fs, ip, 0);
	hiput(fs, ip);
	hiput(fs, dp);
	poperror();
	csync();
	dev->logwrite = nil;
	clean("revoke");
	crashpoints(base, m2);
	endround();
	/* a checkpoint at the commit that freed it lets it be had */
	if(got == x && nck == 0)
		fail("revoke: block %llu, freed and in the journal, had again", x);
}

static void
crashes(int rounds)
{
	uchar uuid[16], *base, *m2;
	int i;

	/* a small file system of its own, so a crash's copy of the disk is quick */
	hunmount(fs);
	for(i = 0; i < Nnode; i++)
		free(node[i].data);
	memset(node, 0, sizeof node);
	memset(uuid, 9, sizeof uuid);
	hformat(dev, Ncrashblk, "crash", uuid);
	mount();
	node[0].used = 1;
	node[0].isdir = 1;
	node[0].ino = Iroot;
	base = malloc(Ncrashblk * Hbsize);
	m2 = malloc(Ncrashblk * Hbsize);
	if(base == nil || m2 == nil)
		fail("no memory");
	crashing = 1;
	for(step = 0; step < rounds; step++)
		if(step % 4 == 3)
			revokeround(base, m2);
		else
			crashround(base, m2);
	crashing = 0;
	free(base);
	free(m2);
	remount(1);
	everything();
}

/* Blocks the host's cache holds pinned: after an unmount, none. */
static int
npinned(Bdev *d)
{
	Buf *b;
	int n;

	n = 0;
	for(b = d->all; b != nil; b = b->next)
		if(b->flags & Bpinned)
			n++;
	return n;
}

/*
 * What the kernel review found (2026-11-26): a transaction too large for
 * the journal left a block pinned that no discard would find; a rename
 * whose retry commit failed kept its inode, so the file system could
 * never be unmounted. Each on a small file system of its own.
 */
static void
journaledges(void)
{
	uchar uuid[16];
	Hinode *dp, *sub, *ip;
	char name[64];
	u64 off;
	int i, bad;

	hunmount(fs);
	memset(uuid, 5, sizeof uuid);
	hformat(dev, Ncrashblk, "edges", uuid);
	mount();

	/* a transaction the journal can't hold: broken, and nothing of it left pinned */
	fs->jused = fs->sb.jlen - 3;
	dp = get(0);
	if(!waserror()){
		hiput(fs, hcreate(fs, dp, "toobig", 0644, 0));
		fail("edges: a transaction past the journal's end");
	}
	if(strstr(herrstr(), "too large") == nil || !fs->broken)
		fail("edges: too large: '%s', broken %d", herrstr(), fs->broken);
	hiput(fs, dp);
	clean("edges");
	if(waserror())
		fail("edges: unmount: %s", herrstr());
	hunmount(fs);
	poperror();
	if(npinned(dev) != 0)
		fail("edges: %d blocks pinned after the unmount", npinned(dev));
	bforget(dev);
	mount();
	if(waserror())
		fail("edges: %s", herrstr());
	dp = get(0);
	if(hlookup(fs, dp, "toobig", 6) != 0)
		fail("edges: the transaction too large reached the disk");

	/*
	 * A rename that needs a block when the only free one waits for a
	 * commit, which then fails: the error, and the inode let go.
	 */
	sub = hcreate(fs, dp, "rf", DMDIR|0755, 0);
	for(i = 0; i < 6; i++){
		snprint(name, sizeof name, "a%d-eleven-", i);	/* 10 bytes: six records fill 144 of the inode's 160 */
		hiput(fs, hcreate(fs, sub, name, 0644, 0));
	}
	if((sub->d.flags & Finline) == 0)
		fail("edges: rf isn't inline");
	ip = hcreate(fs, dp, "victim", 0644, 0);
	memset(buf, 'v', Hbsize);
	hwrite(fs, ip, buf, Hbsize, 0);
	hiput(fs, ip);
	ip = hcreate(fs, dp, "filler", 0644, 0);
	poperror();
	memset(buf, 'f', sizeof buf);
	for(off = 0; ; off += Maxwrite){
		if(waserror()){
			strcpy(err, herrstr());
			expect("edges: filling", Efull, nil);
			break;
		}
		hwrite(fs, ip, buf, Maxwrite, off);
		poperror();
	}
	for(;; off += Hbsize){
		if(waserror())
			break;
		hwrite(fs, ip, buf, Hbsize, off);
		poperror();
	}
	hiput(fs, ip);
	if(waserror())
		fail("edges: %s", herrstr());
	hsync(fs);
	hremove(fs, dp, "victim");
	poperror();
	if(fs->sb.nfree != fs->nexcl || fs->nexcl == 0)
		fail("edges: %llu free, %llu waiting", fs->sb.nfree, fs->nexcl);
	faultrate = 1000;
	writefaults = 1;
	dev->fault = fault;
	bad = 0;
	if(waserror()){
		bad = 1;
		strcpy(err, herrstr());
	}else{
		hrename(fs, sub, "a0-eleven-", "a0-now-a-name-of-forty-bytes-or-so-xxxxx");
		poperror();
	}
	dev->fault = nil;
	writefaults = 0;
	if(!bad || !fs->broken)
		fail("edges: a rename whose retry's commit failed: error %d, broken %d", bad, fs->broken);
	hiput(fs, sub);
	hiput(fs, dp);
	clean("edges");
	if(waserror())
		fail("edges: unmount after the rename: %s", herrstr());
	hunmount(fs);
	poperror();
	if(npinned(dev) != 0)
		fail("edges: %d blocks pinned after the unmount", npinned(dev));
	bforget(dev);
	mount();
	if(waserror())
		fail("edges: unmount: %s", herrstr());
	hunmount(fs);
	poperror();
	check("the edges");
	mount();
}

int
main(int argc, char **argv)
{
	long steps;

	setvbuf(stdout, nil, _IONBF, 0);
	seed = argc > 1 ? strtoull(argv[1], nil, 10) : 1;
	steps = argc > 2 ? strtol(argv[2], nil, 10) : 20000;
	rng = seed * 2654435761ULL + 88172645463325252ULL;
	nblock = 1024 + rnd(4) * 1024;		/* 4 to 16 MB */
	mem = calloc(nblock, Hbsize);
	if(mem == nil)
		fail("no memory");
	dev = bdevmem(mem, nblock);
	hosttime = 1700000000LL * 1000000000LL;

	phase = "basics";
	basics();
	phase = "names";
	names();
	phase = "halt";
	halts();
	phase = "random";
	randomops(steps);
	phase = "faults";
	faults(steps / 4);
	phase = "damage";
	damage();
	phase = "review";
	review();
	phase = "regrow";
	regrow();
	phase = "fragment";
	fragment();
	phase = "random again";
	randomops(steps / 4);
	phase = "orphans";
	orphantest();
	phase = "torn";
	torn();
	mending(steps / 20 > 50 ? steps / 20 : 50);
	bigdirs();
	phase = "crash";
	crashes(steps / 100 > 10 ? steps / 100 : 10);
	phase = "journal edges";
	journaledges();
	printf("hearthtest: seed %llu: %ld steps on %llu blocks; %d faults, %d of %d episodes ending read only; "
		"%ld crashes (%ld with a write torn), %ld replays cut short: ok\n",
		seed, steps, nblock, nfaults, nbroken, nepisode, ncrash, ntears, nreplay);
	hunmount(fs);
	bdevclose(dev);
	free(mem);
	return 0;
}
