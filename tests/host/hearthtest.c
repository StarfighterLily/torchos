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
 * and running out of space and inodes' room; then crashes, at points
 * through the writes of rounds of operations, each replayed and
 * compared. Exits 1 at the first difference, saying the seed and step
 * to run again.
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
 * was removed while held, so it isn't marked clean (the inode is never
 * freed). The disk is put back as it was after each.
 */
static void
halts(void)
{
	uchar *saved;
	Hinode *dp, *ip, *rp;
	Hfs *f2;
	int i, found;

	remount(1);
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
		if(f2->unclean != i)
			fail("halt %d: unclean %d", i, f2->unclean);
		if(found != (i == 0))
			fail("halt %d: the file %sfound", i, found ? "" : "not ");
		hunmount(f2);
		if(i == 0)
			check("a halt");
		memmove(mem, saved, nblock * Hbsize);
		bforget(dev);
		mount();
	}
	free(saved);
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
	hiput(fs, ip);
	hiput(fs, dp);
	remount(1);
	dp = get(0);
	hremove(fs, dp, "big");
	for(i = 1; i < n; i += 2){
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

typedef struct Wlog Wlog;
struct Wlog {
	u64	no;
	uchar	*data;
};

static Snap	*snaps[Maxsnap];
static int	nsnap;
static Ver	vers[Maxver];
static int	nver;
static Wlog	*wlog;
static long	nwlog, maxwlog;
static long	ncrash, nreplay;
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
	u64 x, got;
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
	if(got == x)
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
	phase = "fragment";
	fragment();
	phase = "random again";
	randomops(steps / 4);
	phase = "crash";
	crashes(steps / 100 > 10 ? steps / 100 : 10);
	phase = "journal edges";
	journaledges();
	printf("hearthtest: seed %llu: %ld steps on %llu blocks; %d faults, %d of %d episodes ending read only; "
		"%ld crashes, %ld replays cut short: ok\n",
		seed, steps, nblock, nfaults, nbroken, nepisode, ncrash, nreplay);
	hunmount(fs);
	bdevclose(dev);
	free(mem);
	return 0;
}
