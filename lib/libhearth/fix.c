/*
 * fix.c: hearthck -f, on the host (tools/hearth/hearthck.c) and on Torch
 * (cmd/hearthck.c) alike (docs/storage.md, "Tools").
 *
 * Hearth's own check (kernel/port/hearth/check.c) finds the problems and
 * this mends them, in an order in which each step can trust the one
 * before:
 *
 *	the journal is replayed, by mounting
 *	inodes: one that can't be read is freed; one whose blocks can't be
 *		right (out of range, another's already, or their list
 *		unreadable) keeps those up to the first that can't
 *	the bitmaps and the counts, from the inodes
 *	directories: a block that isn't one is emptied, an entry that names
 *		nothing, or what another directory has, taken out
 *	files no directory has, put in /lost+found, as i and their number
 *
 * Who comes first has a block two claim: the special files, then lower
 * numbers. Nothing a file holds is changed. The inode table, the bitmaps'
 * own inodes and the name table must be readable: a file system without
 * them isn't mended.
 *
 * The includes are <> for the reason fill.c's are.
 */
#include <hearthsys.h>
#include <hearth.h>

enum {
	Xused	= 1,
	Xdir	= 2,
	Xhome	= 4,		/* the directory that's its parent has an entry for it */
	Xnamed	= 8,		/* a directory has it, and keeps it */
	Xorphan	= 16,		/* it says it was removed while open */
	Maxlost	= 1000,		/* names tried in lost+found */
};

typedef struct Fx Fx;
struct Fx {
	Hfs	*fs;
	uchar	*owned;		/* a bit a block */
	u64	nslot;
	uchar	*state;		/* a byte an inode */
	u64	*parent;
	uchar	*tab;		/* an inode table block */
	uchar	*bits;		/* a bitmap block being made */
	struct Fxname {
		u32	hash;
		u64	off;
	}	*names;
	int	nname, maxname;
	u32	nnames;
	u64	nset, niset;
};

static int
tst(uchar *map, u64 i)
{
	return (map[i/8] >> (i%8)) & 1;
}

static void
set(uchar *map, u64 i)
{
	map[i/8] |= 1 << (i%8);
}

static void
clr(uchar *map, u64 i)
{
	map[i/8] &= ~(1 << (i%8));
}

static void*
emalloc(u64 n)
{
	void *p;

	if((p = malloc(n ? n : 1)) == nil)
		error(Enomem);
	memset(p, 0, n);
	return p;
}

/* block b, for an inode: 0 if it can't be */
static int
claim(Fx *x, u64 b)
{
	if(b < x->fs->dstart || b >= x->fs->sb.nblock - 1 || tst(x->owned, b))
		return 0;
	set(x->owned, b);
	return 1;
}

/* a special file's blocks, which mounting it loaded: they must be its own */
static void
special(Fx *x, Hinode *ip)
{
	int i;
	u32 k;

	hiextload(x->fs, ip);
	for(i = 0; i < ip->next; i++)
		for(k = 0; k < ip->ext[i].len; k++)
			if(!claim(x, ip->ext[i].start + k))
				errorf("special file %llu has a block of another's", ip->d.ino);
	for(i = 0; i < ip->nxblk; i++)
		if(!claim(x, ip->xblk[i]))
			errorf("special file %llu has a block of another's", ip->d.ino);
}

/* one extent, as much as can be had: 0 if that isn't all */
static int
extent(Fx *x, Hinode *ip, Hext *e)
{
	u32 k;

	for(k = 0; k < e->len && claim(x, e->start + k); k++)
		;
	if(k > 0){
		hextroom(ip);
		ip->ext[ip->next].start = e->start;
		ip->ext[ip->next].len = k;
		ip->next++;
		ip->nblk += k;
	}
	return k == e->len;
}

/* an extent block's contents into tab: 0 if it can't be read */
static int
readext(Fx *x, u64 no)
{
	Buf *b;

	if(waserror())
		return 0;
	b = hmread(x->fs, no, Kext);
	poperror();
	memmove(x->tab, b->data, Hbsize);
	brelse(b);
	return 1;
}

/* the extents from the first that can't be right on forgotten: 1 if there was one */
static int
extents(Fx *x, Hinode *ip)
{
	Hext e;
	u64 no;
	int i, need, whole;

	ip->extloaded = 1;
	whole = 1;
	for(i = 0; i < Hnext && whole; i++){
		hextunpack(&e, ip->d.map + i*8);
		if(e.len == 0)
			break;
		whole = extent(x, ip, &e);
	}
	for(no = ip->d.extblk; no != 0 && whole; ){
		/* there's one only past a full inode, or a full block */
		if(i < (ip->nxblk == 0 ? Hnext : Hextper) || !claim(x, no)){
			whole = 0;
			break;
		}
		hxblkroom(ip, ip->nxblk+1);
		ip->xblk[ip->nxblk++] = no;
		if(!readext(x, no)){
			whole = 0;
			break;
		}
		for(i = 0; i < Hextper && whole; i++){
			hextunpack(&e, x->tab + 8 + i*8);
			if(e.len == 0)
				break;
			whole = extent(x, ip, &e);
		}
		no = hg64(x->tab);
	}
	need = ip->next > Hnext ? (ip->next - Hnext + Hextper - 1) / Hextper : 0;
	while(ip->nxblk > need){
		whole = 0;
		ip->nxblk--;
		clr(x->owned, ip->xblk[ip->nxblk]);
	}
	return !whole;
}

/* blocks past those the length needs, forgotten */
static void
cut(Fx *x, Hinode *ip, u64 keep)
{
	Hext *l;
	int need;

	while(ip->nblk > keep){
		l = &ip->ext[ip->next-1];
		clr(x->owned, l->start + l->len - 1);
		l->len--;
		ip->nblk--;
		if(l->len == 0)
			ip->next--;
	}
	need = ip->next > Hnext ? (ip->next - Hnext + Hextper - 1) / Hextper : 0;
	while(ip->nxblk > need){
		ip->nxblk--;
		clr(x->owned, ip->xblk[ip->nxblk]);
	}
}

static void
freeslot(Fx *x, u64 ino, u32 gen, char *why)
{
	Hdinode d;

	print("hearthck: inode %llu: %s: freed\n", ino, why);
	memset(&d, 0, sizeof d);
	d.gen = gen;
	htxbegin(x->fs);
	hslotwrite(x->fs, &d, ino);
	htxend(x->fs);
}

/* a directory of nothing, where the root or lost and found should be */
static void
newdir(Fx *x, u64 ino)
{
	Hdinode d;

	print("hearthck: inode %llu: made again, empty\n", ino);
	memset(&d, 0, sizeof d);
	d.ino = ino;
	d.mode = DMDIR | (ino == Iroot ? 0755 : 0700);
	d.flags = Fused|Finline;
	d.parent = Iroot;
	d.atime = d.mtime = d.ctime = d.btime = nsec();
	htxbegin(x->fs);
	hslotwrite(x->fs, &d, ino);
	htxend(x->fs);
	x->state[ino] = Xused|Xdir;
	x->parent[ino] = Iroot;
}

/* inode ino, as its slot p has it */
static void
inode(Fx *x, u64 ino, uchar *p)
{
	Hinode t;
	Hdinode d;
	u64 blks;
	int dir, changed, isspecial;

	isspecial = ino == Ibmap || ino == Iimap || ino == Inames;
	memset(&t, 0, sizeof t);
	t.extdirty = -1;
	if(hinodeunpack(&t.d, p, ino) < 0){
		if(isspecial)
			errorf("special file %llu is damaged", ino);
		if(ino == Iroot || ino == Ilost)
			newdir(x, ino);
		else
			freeslot(x, ino, hg32(p+28) + 1, "can't be read");
		return;
	}
	if((t.d.flags & Fused) == 0){
		if(ino == Iroot || ino == Ilost)
			newdir(x, ino);
		else if(hg64(p) != 0 || t.d.flags != 0 || t.d.mode != 0 || t.d.length != 0 || t.d.extblk != 0)
			freeslot(x, ino, t.d.gen, "free, but not empty");
		return;
	}
	if(ino < Iroot || (ino > Ilost && ino < Ifirst)){
		freeslot(x, ino, t.d.gen, "kept empty");
		return;
	}
	if(isspecial){
		x->state[ino] = Xused;
		return;		/* mounted, and claimed already */
	}
	d = t.d;
	t.d.flags &= Fused|Finline;	/* one removed while open is freed below, if no directory has it */
	t.d.onext = 0;
	t.d.mode &= DMDIR|DMAPPEND|DMEXCL|0777;
	if(ino == Iroot || ino == Ilost)
		t.d.mode |= DMDIR;
	if(t.d.uid >= x->nnames)
		t.d.uid = 0;
	if(t.d.muid >= x->nnames)
		t.d.muid = 0;
	dir = (t.d.mode & DMDIR) != 0;
	changed = 0;
	if((t.d.flags & Finline) == 0){
		changed = extents(x, &t);
		if(dir)
			t.d.length = t.nblk * Hbsize;
		else{
			blks = (t.d.length + Hbsize - 1) / Hbsize;
			if(t.nblk < blks)
				t.d.length = t.nblk * Hbsize;
			else if(t.nblk > blks){
				cut(x, &t, blks);
				changed = 1;
			}
		}
		if(changed)
			t.extdirty = t.next > 0 ? t.next - 1 : 0;
		if(t.nblk == 0){
			t.d.flags |= Finline;
			memset(t.d.map, 0, Hinline);
			t.extdirty = -1;
			changed = 1;
		}
	}
	if(t.d.flags & Finline){
		t.d.extblk = 0;
		if(t.d.length > Hinline)
			t.d.length = Hinline;
		memset(t.d.map + t.d.length, 0, Hinline - t.d.length);
	}
	if(changed || memcmp(&d, &t.d, sizeof d) != 0){
		print("hearthck: inode %llu: mended: %llu bytes\n", ino, t.d.length);
		htxbegin(x->fs);
		hiupdate(x->fs, &t);
		htxend(x->fs);
	}
	x->state[ino] = Xused | (dir ? Xdir : 0) | (d.flags & Forphan ? Xorphan : 0);
	x->parent[ino] = t.d.parent;
	free(t.ext);
	free(t.xblk);
}

static void
inodes(Fx *x)
{
	Hfs *fs;
	Buf *b;
	u64 fb, ahead;
	uchar *tab;
	int i;

	fs = x->fs;
	/* a copy: mending an inode changes the block, and reading extent blocks uses tab */
	tab = emalloc(Hbsize);
	ahead = 0;
	for(fb = 0; fb < x->nslot / Hinoperblk; fb++){
		if(fb >= ahead)
			ahead = fb + hahead(fs, &fs->inotab, fb, x->nslot/Hinoperblk - fb);
		b = hmread(fs, hbmap(fs, &fs->inotab, fb), Kinode);
		memmove(tab, b->data, Hbsize);
		brelse(b);
		for(i = 0; i < Hinoperblk; i++)
			inode(x, fb*Hinoperblk + i, tab + i*Hinosize);
	}
	free(tab);
}

/* bitmap block fb of f made what x->bits has */
static void
putbits(Fx *x, Hinode *f, u64 fb, char *what)
{
	Buf *b;
	u64 no;

	no = hbmap(x->fs, f, fb);
	if(!waserror()){
		b = hmread(x->fs, no, Kbitmap);
		if(memcmp(b->data, x->bits, Hcontents) == 0){
			brelse(b);
			poperror();
			return;
		}
		brelse(b);
		poperror();
	}
	print("hearthck: %s bitmap block %llu: made again\n", what, fb);
	htxbegin(x->fs);
	b = hmget(x->fs, no);
	memmove(b->data, x->bits, Hcontents);
	hmdirty(x->fs, b, Kbitmap);
	htxend(x->fs);
}

static void
bitmaps(Fx *x)
{
	Hfs *fs;
	u64 fb, i, bit;
	int on;

	fs = x->fs;
	for(fb = 0; fb < fs->bmapf->nblk; fb++){
		memset(x->bits, 0, Hbsize);
		for(i = 0; i < Hbitsper; i++){
			bit = fb*Hbitsper + i;
			if(bit < fs->sb.nblock && tst(x->owned, bit)){
				set(x->bits, i);
				x->nset++;
			}
		}
		putbits(x, fs->bmapf, fb, "block");
	}
	for(fb = 0; fb < fs->imapf->nblk; fb++){
		memset(x->bits, 0, Hbsize);
		for(i = 0; i < Hbitsper; i++){
			bit = fb*Hbitsper + i;
			on = bit < Ifirst || (bit < x->nslot && (x->state[bit] & Xused));
			if(on){
				set(x->bits, i);
				x->niset++;
			}
		}
		putbits(x, fs->imapf, fb, "inode");
	}
	if(fs->sb.nfree != fs->sb.nblock - x->nset || fs->sb.ninode != x->niset || fs->sb.orphan != 0){
		print("hearthck: the superblock's counts: made again\n");
		fs->sb.nfree = fs->sb.nblock - x->nset;
		fs->sb.ninode = x->niset;
		fs->sb.orphan = 0;
		fs->sbdirty = 1;
	}
	/* so that a block free now isn't in the journal, as of when it wasn't */
	hcommit(fs);
	hcheckpoint(fs);
}

/* the records of a directory block, mended: 1 if they were changed */
static int
records(uchar *a)
{
	Hdirent e;
	int off, rl, prev;

	prev = -1;
	for(off = 0; off < Hcontents; off += rl){
		if(hdirrec(a+off, Hcontents-off, &e, &rl) == 0){
			prev = off;
			continue;
		}
		/* from here on free: a record of its own if there's room for one */
		memset(a+off, 0, Hcontents-off);
		if(Hcontents-off >= Hdirhdr || prev < 0)
			hp16(a+off+8, Hcontents-off);
		else
			hp16(a+prev+8, Hcontents-prev);
		return 1;
	}
	return 0;
}

/* dp's blocks, or inline records, made ones a directory may have */
static void
shape(Fx *x, Hinode *dp)
{
	Hdirent e;
	Buf *volatile b;
	u64 fb, no;
	u32 off;
	int rl, bad;

	if(dp->d.flags & Finline){
		for(off = 0; off < dp->d.length; off += rl)
			if(hdirrec(dp->d.map+off, dp->d.length-off, &e, &rl) < 0)
				break;
		if(off >= dp->d.length)
			return;
		print("hearthck: directory %llu: cut short\n", dp->d.ino);
		memset(dp->d.map+off, 0, Hinline-off);
		dp->d.length = off;
		htxbegin(x->fs);
		hiupdate(x->fs, dp);
		htxend(x->fs);
		return;
	}
	for(fb = 0; fb < dp->nblk; fb++){
		no = hbmap(x->fs, dp, fb);
		b = nil;
		bad = 1;
		if(!waserror()){
			b = hmread(x->fs, no, Kdir);
			poperror();
			bad = 0;
		}
		htxbegin(x->fs);
		if(bad){
			b = hmget(x->fs, no);
			hp16(b->data+8, Hcontents);
		}else
			bad = records(b->data);
		if(bad){
			print("hearthck: directory %llu: block %llu: mended\n", dp->d.ino, fb);
			hmdirty(x->fs, b, Kdir);
		}else
			brelse(b);
		htxend(x->fs);
	}
}

static void
addname(Fx *x, u32 hash, u64 off)
{
	struct Fxname *n;
	int max;

	if(x->nname == x->maxname){
		max = x->maxname ? x->maxname*2 : 64;
		n = emalloc(max * sizeof *n);
		if(x->nname > 0)
			memmove(n, x->names, x->nname * sizeof *n);
		free(x->names);
		x->names = n;
		x->maxname = max;
	}
	x->names[x->nname].hash = hash;
	x->names[x->nname].off = off;
	x->nname++;
}

/* an entry of dp's whose name one before it has: 1, and the entry */
static int
twice(Fx *x, Hinode *dp, Hdirent *b)
{
	struct Fxname t;
	Hdirent a;
	u64 off;
	int i, j, gap;

	x->nname = 0;
	for(off = 0; hdirnext(x->fs, dp, &off, &a); )
		addname(x, crc32c(0, a.name, a.namelen), a.at);
	/* Shell's sort, by hash, then where */
	for(gap = x->nname/2; gap > 0; gap /= 2)
		for(i = gap; i < x->nname; i++)
			for(j = i - gap; j >= 0 && (x->names[j].hash > x->names[j+gap].hash ||
			    (x->names[j].hash == x->names[j+gap].hash && x->names[j].off > x->names[j+gap].off)); j -= gap){
				t = x->names[j];
				x->names[j] = x->names[j+gap];
				x->names[j+gap] = t;
			}
	for(i = 0; i < x->nname; i++)
		for(j = i+1; j < x->nname && x->names[j].hash == x->names[i].hash; j++){
			off = x->names[i].off;
			hdirnext(x->fs, dp, &off, &a);
			off = x->names[j].off;
			hdirnext(x->fs, dp, &off, b);
			if(a.namelen == b->namelen && memcmp(a.name, b->name, a.namelen) == 0)
				return 1;
		}
	return 0;
}

static void
drop(Fx *x, Hinode *dp, Hdirent *e, char *why)
{
	print("hearthck: directory %llu: entry '%s': %s: taken out\n", dp->d.ino, e->name, why);
	htxbegin(x->fs);
	hdirdelat(x->fs, dp, e->at);
	htxend(x->fs);
}

static int
namable(char *name, int len)
{
	if(waserror())
		return 0;
	hcheckname(name, len);
	poperror();
	return 1;
}

/* may an entry name ino? */
static int
target(Fx *x, u64 ino)
{
	return ino >= Ifirst && ino < x->nslot && (x->state[ino] & Xused);
}

/* every directory's blocks, then which entries are where their file says its parent is */
static void
directories1(Fx *x)
{
	Hinode *dp;
	Hdirent e;
	u64 ino, off;

	for(ino = Iroot; ino < x->nslot; ino++){
		if((x->state[ino] & Xdir) == 0)
			continue;
		dp = higet(x->fs, ino);
		hiextload(x->fs, dp);
		shape(x, dp);
		while(twice(x, dp, &e))
			drop(x, dp, &e, "there twice");
		for(off = 0; hdirnext(x->fs, dp, &off, &e); )
			if(target(x, e.ino) && x->parent[e.ino] == ino)
				x->state[e.ino] |= Xhome;
		hiput(x->fs, dp);
	}
}

/* the parent ino says it has */
static void
setparent(Fx *x, u64 ino, u64 parent)
{
	Hinode *ip;

	x->parent[ino] = parent;
	ip = higet(x->fs, ino);
	ip->d.parent = parent;
	htxbegin(x->fs);
	hiupdate(x->fs, ip);
	htxend(x->fs);
	hiput(x->fs, ip);
}

/* the entry says what its file is */
static void
settype(Fx *x, Hinode *dp, Hdirent *e, int type)
{
	Buf *b;

	print("hearthck: directory %llu: entry '%s': its type: mended\n", dp->d.ino, e->name);
	htxbegin(x->fs);
	if(dp->d.flags & Finline){
		dp->d.map[e->at+11] = type;
		hiupdate(x->fs, dp);
	}else{
		b = hmread(x->fs, hbmap(x->fs, dp, e->at / Hbsize), Kdir);
		b->data[e->at%Hbsize + 11] = type;
		hmdirty(x->fs, b, Kdir);
	}
	htxend(x->fs);
}

/* each entry kept, or taken out: a file is in one directory, its parent if that has it */
static void
directories2(Fx *x)
{
	Hinode *dp;
	Hdirent e;
	u64 ino, off;
	char *why;
	int type;

	for(ino = Iroot; ino < x->nslot; ino++){
		if((x->state[ino] & Xdir) == 0)
			continue;
		dp = higet(x->fs, ino);
		for(off = 0; hdirnext(x->fs, dp, &off, &e); ){
			why = nil;
			if(!namable(e.name, e.namelen))
				why = "a name no file can have";
			else if(!target(x, e.ino))
				why = "names no file";
			else if(x->state[e.ino] & Xnamed)
				why = "another directory has its file";
			else if((x->state[e.ino] & Xhome) && x->parent[e.ino] != ino)
				why = "its file's parent has it";
			if(why != nil){
				drop(x, dp, &e, why);
				if(dp->d.flags & Finline)
					off = e.at;	/* the rest moved up */
				continue;
			}
			x->state[e.ino] |= Xnamed;
			if(x->parent[e.ino] != ino){
				print("hearthck: inode %llu: its parent: mended\n", e.ino);
				setparent(x, e.ino, ino);
			}
			type = x->state[e.ino] & Xdir ? Tdir : Tfile;
			if(e.type != type)
				settype(x, dp, &e, type);
		}
		hiput(x->fs, dp);
	}
	if(x->parent[Iroot] != Iroot)
		setparent(x, Iroot, Iroot);
}

/* /lost+found, made if there's none; another name if that's a file */
static Hinode*
lostdir(Fx *x)
{
	Hinode *root, *dp;
	char name[32];
	u64 ino;
	int i;

	root = higet(x->fs, Iroot);
	for(i = 0; i < Maxlost; i++){
		if(i == 0)
			snprint(name, sizeof name, "lost+found");
		else
			snprint(name, sizeof name, "lost+found.%d", i);
		ino = hlookup(x->fs, root, name, strlen(name));
		if(ino == 0){
			dp = hcreate(x->fs, root, name, DMDIR|0700, 0);
			if(dp->d.ino < x->nslot){
				x->state[dp->d.ino] = Xused|Xdir|Xnamed;
				x->parent[dp->d.ino] = Iroot;
			}
			hiput(x->fs, root);
			return dp;
		}
		dp = higet(x->fs, ino);
		if(dp->d.mode & DMDIR){
			hiput(x->fs, root);
			return dp;
		}
		hiput(x->fs, dp);
	}
	error("no name left for lost+found");
}

/* a file no directory has, put in lost+found */
static void
attach(Fx *x, u64 ino)
{
	Hinode *lost;
	char name[40];
	int i;

	lost = lostdir(x);
	for(i = 0; ; i++){
		if(i == 0)
			snprint(name, sizeof name, "i%llu", ino);
		else if(i < Maxlost)
			snprint(name, sizeof name, "i%llu.%d", ino, i);
		else
			error("no name left in lost+found");
		if(hlookup(x->fs, lost, name, strlen(name)) == 0)
			break;
	}
	print("hearthck: inode %llu: in no directory: now lost+found/%s\n", ino, name);
	htxbegin(x->fs);
	hdiradd(x->fs, lost, name, strlen(name), ino, x->state[ino] & Xdir ? Tdir : Tfile);
	htxend(x->fs);
	setparent(x, ino, lost->d.ino);
	x->state[ino] |= Xnamed;
	hiput(x->fs, lost);
}

/* is ino under the root? if not, *top is a directory its parents lead round to */
static int
rooted(Fx *x, u64 ino, u64 *top)
{
	u64 p, n;

	p = ino;
	for(n = 0; n <= x->nslot && p != Iroot; n++){
		if(p >= x->nslot)
			return 1;	/* lost+found, made after the table was read */
		p = x->parent[p];
	}
	*top = p;
	return p == Iroot;
}

/* a file removed while open, that no directory has: freed, now that the bitmaps can be trusted */
static void
discard(Fx *x, u64 ino)
{
	Hinode *ip;

	print("hearthck: inode %llu: removed while open: freed\n", ino);
	ip = higet(x->fs, ino);
	ip->removed = 1;
	hiput(x->fs, ip);
	if(x->fs->broken)
		error(Ebroken);		/* and why has been said */
	x->state[ino] = 0;
}

static void
lost(Fx *x)
{
	Hinode *dp;
	Hdirent e;
	u64 ino, top, off;

	for(ino = Ifirst; ino < x->nslot; ino++)
		if((x->state[ino] & (Xused|Xnamed|Xorphan)) == (Xused|Xorphan) && (x->state[ino] & Xdir) == 0)
			discard(x, ino);
		else if((x->state[ino] & (Xused|Xnamed)) == Xused)
			attach(x, ino);	/* a directory too: it was empty, if it was one removed, but may not be */
	/* directories in a ring, each in another and none under the root: cut, at one of them */
	for(ino = Ifirst; ino < x->nslot; ino++){
		if((x->state[ino] & Xdir) == 0 || rooted(x, ino, &top))
			continue;
		dp = higet(x->fs, x->parent[top]);
		for(off = 0; hdirnext(x->fs, dp, &off, &e); )
			if(e.ino == top){
				drop(x, dp, &e, "it's in itself");
				break;
			}
		hiput(x->fs, dp);
		attach(x, top);
	}
}

static u32
countnames(Hfs *fs)
{
	Buf *b;
	u64 fb;
	u32 n;
	int i;

	n = 0;
	for(fb = 0; fb < fs->namesf->d.length / Hbsize; fb++){
		b = hmread(fs, hbmap(fs, fs->namesf, fb), Knames);
		for(i = 0; i < Hnameper && b->data[i*Hnamesz] != 0; i++)
			n++;
		brelse(b);
		if(i < Hnameper)
			break;
	}
	return n;
}

/* the file system let go, whatever state an error left it in */
static void
letgo(Hfs *fs)
{
	fs->broken = 1;		/* write nothing more; what committed stands */
	while(fs->inodes != nil && (fs->inodes != fs->bmapf && fs->inodes != fs->imapf && fs->inodes != fs->namesf)){
		fs->inodes->ref = 1;
		fs->inodes->removed = 0;
		hiput(fs, fs->inodes);
	}
	if(waserror())
		return;
	hunmount(fs);
	poperror();
}

/*
 * Mend what's wrong, as far as it can be: 0, or -1 having said why not.
 * The journal has been replayed (hfix), so the mount finds it empty.
 */
static int
mend(Bdev *dev)
{
	Fx *x;
	u64 b;
	int r;

	x = malloc(sizeof *x);
	if(x == nil){
		print("hearthck: %s\n", Enomem);
		return -1;
	}
	memset(x, 0, sizeof *x);
	r = 0;
	if(waserror()){
		print("hearthck: can't mend it: %s\n", herrstr());
		if(x->fs != nil)
			letgo(x->fs);
		r = -1;
	}else{
		x->fs = hmountkeep(dev);
		x->nslot = x->fs->inotab.d.length / Hinosize;
		x->owned = emalloc((x->fs->sb.nblock + 7) / 8);
		x->state = emalloc(x->nslot);
		x->parent = emalloc(x->nslot * sizeof x->parent[0]);
		x->tab = emalloc(Hbsize);
		x->bits = emalloc(Hbsize);
		for(b = 0; b < x->fs->dstart; b++)
			set(x->owned, b);
		set(x->owned, x->fs->sb.nblock - 1);
		x->nnames = countnames(x->fs);
		special(x, &x->fs->inotab);
		special(x, x->fs->bmapf);
		special(x, x->fs->imapf);
		special(x, x->fs->namesf);
		inodes(x);
		bitmaps(x);
		directories1(x);
		directories2(x);
		lost(x);
		x->fs->sb.checked = nsec();
		x->fs->sbdirty = 1;
		hunmount(x->fs);
		poperror();
	}
	free(x->owned);
	free(x->state);
	free(x->parent);
	free(x->tab);
	free(x->bits);
	free(x->names);
	free(x);
	return r;
}

/*
 * hearthck -f: the journal replayed, the file system checked, and mended
 * if it needs to be and checked again: how many problems there were, and
 * in *left how many there are.
 */
int
hfix(Bdev *dev, int verbose, int *left)
{
	int n;

	if(waserror())
		print("hearthck: the journal: %s\n", herrstr());
	else{
		hunmount(hmountkeep(dev));
		poperror();
	}
	*left = n = hcheck(dev, verbose);
	if(n == 0 || mend(dev) < 0)
		return n;
	*left = hcheck(dev, verbose);
	if(*left == 0)
		print("hearthck: mended\n");
	return n;
}
