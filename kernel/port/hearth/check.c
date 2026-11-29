/*
 * check.c: hearthck (docs/storage.md, "Tools"). Reads everything and
 * trusts nothing it can work out for itself: every inode's CRC and
 * extents, every block owned once and the bitmap agreeing, every
 * directory entry naming a live inode whose parent is that directory,
 * every inode named exactly once and reachable from the root, the
 * inode bitmap, the counts, the names. It mounts the file system read
 * only and changes nothing (lib/libhearth/fix.c is -f). A file system
 * whose journal holds transactions to replay can't be mounted read only,
 * so it says that and checks nothing more.
 */
#include "hearthsys.h"
#include "hearth.h"

enum {
	Cused	= 1,
	Cdir	= 2,
	Cbad	= 4,		/* unreadable: its blocks and entries aren't known */
	Corphan	= 8,		/* removed while open */
	Clisted	= 16,		/* and in the list of them */
	Maxsay	= 20,		/* problems of one kind printed */
};

typedef struct Cname Cname;
struct Cname {
	u32	hash;
	u64	off;
};

typedef struct Ck Ck;
struct Ck {
	Hfs	*fs;
	int	nerr;
	uchar	*owned;		/* a bit a block: something has it */
	u64	nslot;
	uchar	*state;		/* a byte an inode: C* */
	u64	*parent;
	u32	*nref;
	uchar	*tab;		/* an inode table block, copied */
	Cname	*names;		/* a directory's, for twice */
	int	nname, maxname;
	u32	nnames;
	u64	nfile, ndir, nowned;
	int	said[8];
};

enum { Sblock, Sinode, Sentry, Sbmap, Simap, Sother };

static int
say(Ck *c, int kind)
{
	c->nerr++;
	if(c->said[kind]++ < Maxsay)
		return 1;
	if(c->said[kind] == Maxsay+1)
		print("hearthck: more problems of this kind not shown\n");
	return 0;
}

static int
tst(uchar *map, u64 i)
{
	return (map[i/8] >> (i%8)) & 1;
}

static void
claim(Ck *c, u64 start, u64 n, u64 ino)
{
	u64 b;

	for(b = start; b < start+n; b++){
		if(b < c->fs->dstart || b >= c->fs->sb.nblock - 1){
			if(say(c, Sblock))
				print("hearthck: inode %llu: block %llu out of range\n", ino, b);
			continue;
		}
		if(tst(c->owned, b)){
			if(say(c, Sblock))
				print("hearthck: block %llu used twice (inode %llu)\n", b, ino);
			continue;
		}
		c->owned[b/8] |= 1 << (b%8);
		c->nowned++;
	}
}

/* Its extents loaded, and its blocks and extent blocks claimed: 0, or -1. */
static int
extents(Ck *c, Hinode *ip)
{
	int i;

	if(waserror()){
		if(say(c, Sinode))
			print("hearthck: inode %llu: %s\n", ip->d.ino, herrstr());
		return -1;
	}
	hiextload(c->fs, ip);
	poperror();
	for(i = 0; i < ip->next; i++)
		claim(c, ip->ext[i].start, ip->ext[i].len, ip->d.ino);
	for(i = 0; i < ip->nxblk; i++)
		claim(c, ip->xblk[i], 1, ip->d.ino);
	return 0;
}

static void
loose(Hinode *ip)
{
	free(ip->ext);
	free(ip->xblk);
	memset(ip, 0, sizeof *ip);
}

/*
 * An inline file's bytes past its length are zero. A file of blocks may
 * have anything past its length in its last block after a crash (a write
 * that never committed put it there: data goes home first), so growing
 * one zeroes it (inode.c's write1) and nothing here looks.
 */
static void
tail(Ck *c, Hinode *ip)
{
	u64 i;

	if((ip->d.flags & Finline) == 0)
		return;
	for(i = ip->d.length; i < Hinline; i++)
		if(ip->d.map[i] != 0){
			if(say(c, Sinode))
				print("hearthck: inode %llu: data past its length\n", ip->d.ino);
			return;
		}
}

/* Inode ino from its slot, checked on its own. */
static void
inode(Ck *c, u64 ino, uchar *p)
{
	Hinode t;
	u64 want;
	int dir;

	memset(&t, 0, sizeof t);
	if(hinodeunpack(&t.d, p, ino) < 0){
		c->state[ino] = Cbad;
		if(say(c, Sinode))
			print("hearthck: inode %llu: bad CRC or number\n", ino);
		return;
	}
	if((t.d.flags & Fused) == 0){
		if(hg64(p) != 0 || t.d.flags != 0 || t.d.mode != 0 || t.d.length != 0 || t.d.extblk != 0)
			if(say(c, Sinode))
				print("hearthck: inode %llu: free, but not empty\n", ino);
		if(ino >= Ifirst || ino < Iroot || ino > Ilost)
			return;
		c->state[ino] = Cbad;
		if(say(c, Sinode))
			print("hearthck: inode %llu: special file missing\n", ino);
		return;
	}
	if(ino < Iroot || (ino > Ilost && ino < Ifirst)){
		c->state[ino] = Cbad;
		if(say(c, Sinode))
			print("hearthck: inode %llu: in use, but kept empty\n", ino);
		return;
	}
	dir = (t.d.mode & DMDIR) != 0;
	if(ino < Ifirst && dir != (ino == Iroot || ino == Ilost)){
		if(say(c, Sinode))
			print("hearthck: inode %llu: wrong type\n", ino);
	}
	c->state[ino] = Cused | (dir ? Cdir : 0) | (t.d.flags & Forphan ? Corphan : 0);
	c->parent[ino] = t.d.parent;
	if(t.d.uid >= c->nnames || t.d.muid >= c->nnames)
		if(say(c, Sinode))
			print("hearthck: inode %llu: owner not in the name table\n", ino);
	if(hinodevalid(&t.d) < 0){
		c->state[ino] |= Cbad;
		if(say(c, Sinode))
			print("hearthck: inode %llu: bad flags, mode, length or inline data\n", ino);
		return;
	}
	if(t.d.flags & Finline){
		t.extloaded = 1;
	}else{
		if(extents(c, &t) < 0){
			c->state[ino] |= Cbad;
			loose(&t);
			return;
		}
		want = dir ? t.nblk*Hbsize : (t.d.length + Hbsize - 1)/Hbsize;
		if((dir ? t.d.length : t.nblk) != want || (dir && t.nblk == 0))
			if(say(c, Sinode))
				print("hearthck: inode %llu: length %llu but %llu blocks\n", ino, t.d.length, t.nblk);
	}
	if(dir)
		c->ndir++;
	else{
		c->nfile++;
		tail(c, &t);
	}
	loose(&t);
}

static void
inodes(Ck *c)
{
	Buf *b;
	u64 fb, ino, blk;
	int i;

	for(fb = 0; fb < c->nslot / Hinoperblk; fb++){
		if(waserror()){
			if(say(c, Sinode))
				print("hearthck: inode table block %llu: %s\n", fb, herrstr());
			for(i = 0; i < Hinoperblk; i++)
				c->state[fb*Hinoperblk + i] = Cbad;
			continue;
		}
		blk = hbmap(c->fs, &c->fs->inotab, fb);
		b = hmread(c->fs, blk, Kinode);
		poperror();
		/* a copy: checking an inode reads other blocks, which may be this one */
		memmove(c->tab, b->data, Hbsize);
		brelse(b);
		for(i = 0; i < Hinoperblk; i++){
			ino = fb*Hinoperblk + i;
			inode(c, ino, c->tab + i*Hinosize);
		}
	}
}

static void
entry(Ck *c, u64 dir, Hdirent *e)
{
	if(waserror()){
		if(say(c, Sentry))
			print("hearthck: directory %llu: entry '%s': %s\n", dir, e->name, herrstr());
	}else{
		hcheckname(e->name, e->namelen);
		poperror();
	}
	if(e->ino >= c->nslot || e->ino < Ifirst || (c->state[e->ino] & Cused) == 0){
		if(say(c, Sentry))
			print("hearthck: directory %llu: entry '%s': inode %llu not in use\n", dir, e->name, e->ino);
		return;
	}
	c->nref[e->ino]++;
	if(c->parent[e->ino] != dir)
		if(say(c, Sentry))
			print("hearthck: directory %llu: entry '%s': inode %llu says its parent is %llu\n",
				dir, e->name, e->ino, c->parent[e->ino]);
	if((e->type == Tdir) != ((c->state[e->ino] & Cdir) != 0))
		if(say(c, Sentry))
			print("hearthck: directory %llu: entry '%s': wrong type\n", dir, e->name);
}

/* The names of a directory: a CRC of each and where it is, to find two the same. */
static void
addname(Ck *c, u32 hash, u64 off)
{
	Cname *n;
	int max;

	if(c->nname == c->maxname){
		max = c->maxname ? c->maxname*2 : 64;
		n = malloc(max * sizeof *n);
		if(n == nil)
			error(Enomem);
		memmove(n, c->names, c->nname * sizeof *n);
		free(c->names);
		c->names = n;
		c->maxname = max;
	}
	c->names[c->nname].hash = hash;
	c->names[c->nname].off = off;
	c->nname++;
}

static void
twice(Ck *c, Hinode *dp)
{
	Cname t;
	Hdirent a, b;
	u64 off;
	int i, j, gap;

	/* Shell's sort, by hash: there's no qsort in the kernel */
	for(gap = c->nname/2; gap > 0; gap /= 2)
		for(i = gap; i < c->nname; i++)
			for(j = i - gap; j >= 0 && c->names[j].hash > c->names[j+gap].hash; j -= gap){
				t = c->names[j];
				c->names[j] = c->names[j+gap];
				c->names[j+gap] = t;
			}
	for(i = 1; i < c->nname; i++){
		if(c->names[i].hash != c->names[i-1].hash)
			continue;
		off = c->names[i-1].off;
		hdirnext(c->fs, dp, &off, &a);
		off = c->names[i].off;
		hdirnext(c->fs, dp, &off, &b);
		if(a.namelen == b.namelen && memcmp(a.name, b.name, a.namelen) == 0 && say(c, Sentry))
			print("hearthck: directory %llu: '%s' twice\n", dp->d.ino, a.name);
	}
}

static void
directory(Ck *c, u64 ino)
{
	Hinode *volatile ip;
	Hdirent e;
	u64 off, at;

	ip = nil;
	if(waserror()){
		if(say(c, Sentry))
			print("hearthck: directory %llu: %s\n", ino, herrstr());
		hiput(c->fs, ip);
		return;
	}
	ip = higet(c->fs, ino);
	c->nname = 0;
	off = 0;
	for(;;){
		at = off;	/* hdirnext from here gives this entry again */
		if(!hdirnext(c->fs, ip, &off, &e))
			break;
		entry(c, ino, &e);
		addname(c, crc32c(0, e.name, e.namelen), at);
	}
	twice(c, ip);
	poperror();
	hiput(c->fs, ip);
}

/* Files removed while open, and not closed before the machine stopped: the next mount frees them. */
static void
orphans(Ck *c)
{
	Hinode *ip;
	u64 ino;

	for(ino = c->fs->sb.orphan; ino != 0; ){
		if(ino < Ifirst || ino >= c->nslot || (c->state[ino] & (Cused|Corphan|Cbad|Clisted)) != (Cused|Corphan)){
			if(say(c, Sinode))
				print("hearthck: inode %llu: in the list of files removed while open, and shouldn't be\n", ino);
			return;
		}
		c->state[ino] |= Clisted;
		ip = higet(c->fs, ino);
		ino = ip->d.onext;
		hiput(c->fs, ip);
	}
}

static void
tree(Ck *c)
{
	u64 ino, p, n;

	for(ino = 0; ino < c->nslot; ino++)
		if((c->state[ino] & (Cdir|Cbad)) == Cdir)
			directory(c, ino);
	for(ino = Ifirst; ino < c->nslot; ino++){
		if((c->state[ino] & Cused) == 0)
			continue;
		if(c->state[ino] & Corphan){
			if((c->state[ino] & Clisted) == 0 && say(c, Sinode))
				print("hearthck: inode %llu: removed while open, and never to be freed\n", ino);
			if(c->nref[ino] != 0 && say(c, Sentry))
				print("hearthck: inode %llu: removed, but in %u directories\n", ino, c->nref[ino]);
			continue;
		}
		if(c->nref[ino] != 1){
			if(say(c, Sentry))
				print("hearthck: inode %llu: in %u directories\n", ino, c->nref[ino]);
			continue;
		}
		/* up to the root, in at most as many steps as there are inodes */
		p = ino;
		for(n = 0; n < c->nslot && p != Iroot; n++){
			p = c->parent[p];
			if(p >= c->nslot || (c->state[p] & Cdir) == 0)
				break;
		}
		if(p != Iroot)
			if(say(c, Sentry))
				print("hearthck: inode %llu: not reachable from the root\n", ino);
	}
	if((c->state[Iroot] & Cused) && c->parent[Iroot] != Iroot)
		if(say(c, Sentry))
			print("hearthck: the root's parent is %llu\n", c->parent[Iroot]);
}

/* Bitmap f against what should be set, bits [0, n) of it; the rest clear. */
static u64
bitmap(Ck *c, Hinode *f, u64 n, int which)
{
	Buf *b;
	u64 fb, i, set, bit;
	int want, have;
	char *what;

	what = which == Sbmap ? "block" : "inode";
	set = 0;
	for(fb = 0; fb < f->nblk; fb++){
		if(waserror()){
			if(say(c, which))
				print("hearthck: %s bitmap block %llu: %s\n", what, fb, herrstr());
			continue;
		}
		b = hmread(c->fs, hbmap(c->fs, f, fb), Kbitmap);
		poperror();
		for(i = 0; i < Hbitsper; i++){
			bit = fb*Hbitsper + i;
			have = tst(b->data, i);
			set += have;
			if(bit >= n)
				want = 0;
			else if(which == Sbmap)
				want = tst(c->owned, bit);
			else if(bit < Ifirst)
				want = 1;
			else if(c->state[bit] & Cbad)
				continue;	/* unknown: said already */
			else
				want = (c->state[bit] & Cused) != 0;
			if(have != want && say(c, which))
				print("hearthck: %s %llu: %s in the bitmap, but %s\n", what, bit,
					have ? "allocated" : "free", have ? "not in use" : "in use");
		}
		brelse(b);
	}
	return set;
}

static u32
countnames(Ck *c)
{
	Buf *b;
	u64 fb;
	u32 n;
	int i;

	n = 0;
	for(fb = 0; fb < c->fs->namesf->d.length / Hbsize; fb++){
		b = hmread(c->fs, hbmap(c->fs, c->fs->namesf, fb), Knames);
		for(i = 0; i < Hnameper && b->data[i*Hnamesz] != 0; i++)
			n++;
		brelse(b);
		if(i < Hnameper)
			break;
	}
	return n;
}

static void
copy(Ck *c)
{
	Hsuper s;
	Buf *b;
	u64 no;
	int ok;

	no = c->fs->sb.nblock - 1;
	b = bread(c->fs->dev, no);
	ok = hsealed(b->data, no, Ksuper) && hsuperunpack(&s, b->data) == 0 &&
		memcmp(s.uuid, c->fs->sb.uuid, 16) == 0 && s.nblock == c->fs->sb.nblock;
	brelse(b);
	if(!ok && say(c, Sother))
		print("hearthck: the superblock's copy is bad\n");
	if(c->fs->torn && say(c, Sother))
		print("hearthck: the superblock is bad: its copy used\n");
}

static void
counts(Ck *c, u64 bset, u64 iset)
{
	Hsuper *sb;

	sb = &c->fs->sb;
	if(sb->nfree != sb->nblock - bset && say(c, Sother))
		print("hearthck: superblock says %llu blocks free, the bitmap %llu\n", sb->nfree, sb->nblock - bset);
	if(sb->ninode != iset && say(c, Sother))
		print("hearthck: superblock says %llu inodes, the bitmap %llu\n", sb->ninode, iset);
}

/*
 * The state is on the heap, so what the checks change is still there
 * when an error comes back to a waserror here.
 */
int
hcheck(Bdev *dev, int verbose)
{
	Ck *c;
	u64 bset, iset, b, n;
	Hfs *fs;
	int nerr;

	c = malloc(sizeof *c);
	if(c == nil){
		print("hearthck: %s\n", Enomem);
		return 1;
	}
	memset(c, 0, sizeof *c);
	if(waserror()){
		print("hearthck: %s\n", herrstr());
		free(c);
		return 1;
	}
	c->fs = fs = hmount(dev, 1);
	poperror();
	if(waserror()){
		print("hearthck: %s\n", herrstr());
		c->nerr++;
		goto out;
	}
	if(fs->unclean && verbose)
		print("hearthck: not unmounted cleanly\n");	/* a note: it's mounted, or was when it stopped */
	c->nslot = fs->inotab.d.length / Hinosize;
	n = (fs->sb.nblock + 7) / 8;
	c->owned = malloc(n);
	c->state = malloc(c->nslot);
	c->parent = malloc(c->nslot * sizeof c->parent[0]);
	c->nref = malloc(c->nslot * sizeof c->nref[0]);
	c->tab = malloc(Hbsize);
	if(c->owned == nil || c->state == nil || c->parent == nil || c->nref == nil || c->tab == nil)
		error(Enomem);
	memset(c->owned, 0, n);
	memset(c->state, 0, c->nslot);
	memset(c->parent, 0, c->nslot * sizeof c->parent[0]);
	memset(c->nref, 0, c->nslot * sizeof c->nref[0]);
	for(b = 0; b < fs->dstart; b++)
		c->owned[b/8] |= 1 << (b%8);
	b = fs->sb.nblock - 1;
	c->owned[b/8] |= 1 << (b%8);
	c->nowned = fs->dstart + 1;

	c->nnames = countnames(c);
	if(extents(c, &fs->inotab) < 0)
		error("hearthck: can't read the inode table");
	inodes(c);
	orphans(c);
	tree(c);
	bset = bitmap(c, fs->bmapf, fs->sb.nblock, Sbmap);
	iset = bitmap(c, fs->imapf, c->nslot, Simap);
	counts(c, bset, iset);
	if(fs->sb.flags & Sclean)
		copy(c);
	poperror();
	if(verbose)
		print("hearthck: %llu blocks, %llu free; %llu files, %llu directories; %d problems\n",
			fs->sb.nblock, fs->sb.nblock - c->nowned, c->nfile, c->ndir, c->nerr);
out:
	free(c->owned);
	free(c->state);
	free(c->parent);
	free(c->nref);
	free(c->tab);
	free(c->names);
	if(waserror())
		c->nerr++;
	else{
		hunmount(fs);
		poperror();
	}
	nerr = c->nerr;
	free(c);
	return nerr;
}
