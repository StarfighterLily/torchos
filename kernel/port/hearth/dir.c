/*
 * dir.c: directories, creating and removing files, and the name table
 * (docs/storage.md, "Directories", "Byte by byte").
 *
 * A directory's records tile its area: the inline data (length bytes) or
 * each block's Hcontents bytes. A record with inode 0 is free space; a
 * live record may have room after its name, which a new entry can take.
 *
 * A directory of more than a block has an index in memory (Hidx), made
 * when it's first searched and kept while it's one of the last Hnidx
 * used: where each name is, and which blocks have room. It only says
 * where to look: the record there is read and compared. Every change to a
 * directory goes through hdiradd and the two hdirdels, which keep it, and
 * moves the directory's version on; an index of another version is made
 * again. Without one (no memory, or Hidxmax would be passed) every block
 * is read.
 */
#include "hearthsys.h"
#include "hearth.h"

enum { Gone = ~0U };

static void
putrec(uchar *p, u64 ino, int reclen, char *name, int len, int type)
{
	memset(p, 0, reclen);
	hp64(p, ino);
	hp16(p+8, reclen);
	p[10] = len;
	p[11] = type;
	memmove(p+Hdirhdr, name, len);
}

/*
 * The record at off in an area of size bytes; -1 if it's malformed
 * (the caller says which block).
 */
static int
rec(uchar *a, int size, int off, Hdirent *e, int *rl)
{
	return hdirrec(a+off, size-off, e, rl);
}

/* Where name is in the area: its offset and the record before it's, or -1. */
static int
find(uchar *a, int size, char *name, int len, int *prev, int *bad)
{
	Hdirent e;
	int off, rl, last;

	*bad = 0;
	last = -1;
	for(off = 0; off < size; off += rl){
		if(rec(a, size, off, &e, &rl) < 0){
			*bad = 1;
			return -1;
		}
		if(e.ino != 0 && e.namelen == len && memcmp(e.name, name, len) == 0){
			*prev = last;
			return off;
		}
		last = off;
	}
	return -1;
}

/* Room for a record of need bytes: put it there, and where that was in *at; 0 if there's none. */
static int
fit(uchar *a, int size, int need, u64 ino, char *name, int len, int type, int *at, int *bad)
{
	Hdirent e;
	int off, rl, used;

	*bad = 0;
	for(off = 0; off < size; off += rl){
		if(rec(a, size, off, &e, &rl) < 0){
			*bad = 1;
			return 0;
		}
		used = e.ino != 0 ? hrecsize(e.namelen) : 0;
		if(rl - used < need)
			continue;
		if(used != 0)
			hp16(a+off+8, used);
		*at = off + used;
		putrec(a+off+used, ino, rl-used, name, len, type);
		return 1;
	}
	return 0;
}

static void
dirbad(Hfs *fs, Hinode *dp, Buf *b)
{
	u64 no;

	if(b == nil)
		errorf("hearth: inode %llu: bad directory", dp->d.ino);
	no = b->no;
	brelse(b);
	hbad(fs, no);
}

static void
idxdrop(Hidx *x)
{
	free(x->v);
	free(x->room);
	memset(x, 0, sizeof *x);
}

void
hidxfree(Hfs *fs)
{
	int i;

	for(i = 0; i < Hnidx; i++)
		idxdrop(&fs->idx[i]);
}

/* the largest record a directory block has room for; 0 if it's malformed, which whoever looks there finds */
static int
room(uchar *a)
{
	Hdirent e;
	int off, rl, n, most;

	most = 0;
	for(off = 0; off < Hcontents; off += rl){
		if(rec(a, Hcontents, off, &e, &rl) < 0)
			return 0;
		n = rl - (e.ino != 0 ? hrecsize(e.namelen) : 0);
		if(n > most)
			most = n;
	}
	return most;
}

/* the entry at off, put in the table: 0 if it's too full */
static int
idxadd(Hidx *x, u32 hash, u64 off)
{
	u32 i;

	if(x->used + x->used/3 >= x->cap)
		return 0;
	for(i = hash & (x->cap-1); x->v[i].at != 0 && x->v[i].at != Gone; i = (i+1) & (x->cap-1))
		;
	if(x->v[i].at == 0)
		x->used++;
	x->v[i].hash = hash;
	x->v[i].at = off/4 + 1;
	return 1;
}

static void
idxdel(Hidx *x, u32 hash, u64 off)
{
	u32 i;

	for(i = hash & (x->cap-1); x->v[i].at != 0; i = (i+1) & (x->cap-1))
		if(x->v[i].at == off/4 + 1 && x->v[i].hash == hash){
			x->v[i].at = Gone;
			return;
		}
}

/* room for one more block */
static int
idxblk(Hidx *x)
{
	u16 *r;
	u64 n;

	if(x->nblk < x->maxblk)
		return 1;
	n = x->maxblk ? x->maxblk*2 : 64;
	if((r = malloc(n * sizeof *r)) == nil)
		return 0;
	memmove(r, x->room, x->nblk * sizeof *r);
	free(x->room);
	x->room = r;
	x->maxblk = n;
	return 1;
}

/* dp's entries into the empty index x: 0 if there's no memory for them */
static int
idxfill(Hfs *fs, Hidx *x, Hinode *dp, u32 cap)
{
	Hdirent e;
	Buf *b;
	u64 fb, ahead;
	int off, rl, ok;

	if((x->v = malloc(cap * sizeof x->v[0])) == nil)
		return 0;
	memset(x->v, 0, cap * sizeof x->v[0]);
	x->cap = cap;
	ahead = 0;
	for(fb = 0; fb < dp->d.length / Hbsize; fb++){
		if(!idxblk(x))
			return 0;
		if(fb >= ahead)
			ahead = fb + hahead(fs, dp, fb, dp->d.length/Hbsize - fb);
		b = hmread(fs, hbmap(fs, dp, fb), Kdir);
		ok = 1;
		for(off = 0; off < Hcontents && ok; off += rl){
			if(rec(b->data, Hcontents, off, &e, &rl) < 0)
				dirbad(fs, dp, b);
			if(e.ino != 0)
				ok = idxadd(x, crc32c(0, e.name, e.namelen), fb*Hbsize + off);
		}
		x->room[x->nblk++] = room(b->data);
		brelse(b);
		if(!ok)
			return 0;
	}
	x->ino = dp->d.ino;
	x->gen = dp->d.gen;
	x->vers = dp->d.vers;
	return 1;
}

/*
 * dp's index, made if it hasn't one that's right: nil if it's of one
 * block, or too large, or there's no memory. The table is for as many
 * entries as the blocks could hold of 12-byte names (the hash's places
 * are cheap), and made twice the size if that's too few, up to Hidxmax
 * for all of the indexes; the least recently used go to make room.
 */
static Hidx*
index(Hfs *fs, Hinode *dp)
{
	Hidx *volatile x;
	Hidx *old;
	u64 total;
	u32 cap;
	int i;

	if((dp->d.flags & Finline) || dp->d.length <= Hbsize)
		return nil;
	x = nil;
	for(i = 0; i < Hnidx; i++)
		if(fs->idx[i].ino == dp->d.ino)
			x = &fs->idx[i];
	if(x != nil && x->gen == dp->d.gen && (x->v == nil || x->vers == dp->d.vers)){
		x->clock = ++fs->idxclock;
		return x->v != nil ? x : nil;
	}
	if(x != nil)
		idxdrop(x);
	for(cap = 256; cap < dp->d.length / 24 * 2 && cap < Hidxmax; cap <<= 1)
		;
	for(; cap <= Hidxmax; cap <<= 1){
		for(;;){
			x = old = nil;
			total = 0;
			for(i = 0; i < Hnidx; i++){
				if(fs->idx[i].ino == 0)
					x = &fs->idx[i];
				else if(old == nil || fs->idx[i].clock < old->clock)
					old = &fs->idx[i];
				total += fs->idx[i].cap;
			}
			if(x != nil && total + cap <= Hidxmax)
				break;
			idxdrop(old);
		}
		if(waserror()){
			/* a bad block: a search finds what's before it, and says so if it gets there */
			idxdrop(x);
			break;
		}
		if(idxfill(fs, x, dp, cap)){
			poperror();
			fs->nidxmade++;
			x->clock = ++fs->idxclock;
			return x;
		}
		poperror();
		i = x->v == nil || x->used + x->used/3 < x->cap;	/* not the table: there's no memory */
		idxdrop(x);
		if(i)
			return nil;
	}
	/* too large, or damaged: remembered, not tried at every search (directories don't shrink) */
	x->ino = dp->d.ino;
	x->gen = dp->d.gen;
	x->clock = ++fs->idxclock;
	return nil;
}

/*
 * The directory was changed and its version moved on, and x (nil if it
 * has none) with it: entry hash at off came (1) or went (0), in a block
 * that then was b.
 */
static void
idxchanged(Hidx *x, Hinode *dp, u32 hash, u64 off, int came, uchar *b)
{
	u64 fb;

	if(x == nil)
		return;
	fb = off / Hbsize;
	if(fb == x->nblk){
		if(!idxblk(x)){
			idxdrop(x);
			return;
		}
		x->nblk++;
	}
	x->room[fb] = room(b);
	if(!came)
		idxdel(x, hash, off);
	else if(!idxadd(x, hash, off)){
		idxdrop(x);
		return;
	}
	x->vers = dp->d.vers;
}

/*
 * Where name is in a directory of blocks with index x: its block, held,
 * with *off where in it, *prev the record before's (or -1) and *fb which
 * block of the directory; nil if it isn't there.
 */
static Buf*
idxfind(Hfs *fs, Hidx *x, Hinode *dp, char *name, int len, u64 *fb, int *off, int *prev)
{
	Buf *b;
	u64 at;
	u32 hash, i;
	int bad;

	hash = crc32c(0, name, len);
	for(i = hash & (x->cap-1); x->v[i].at != 0; i = (i+1) & (x->cap-1)){
		if(x->v[i].at == Gone || x->v[i].hash != hash)
			continue;
		at = (u64)(x->v[i].at - 1) * 4;
		*fb = at / Hbsize;
		b = hmread(fs, hbmap(fs, dp, *fb), Kdir);
		*off = find(b->data, Hcontents, name, len, prev, &bad);
		if(bad)
			dirbad(fs, dp, b);
		if(*off >= 0)
			return b;
		brelse(b);
	}
	return nil;
}

/* the same in any directory of blocks */
static Buf*
blkfind(Hfs *fs, Hinode *dp, char *name, int len, u64 *fb, int *off, int *prev)
{
	Hidx *x;
	Buf *b;
	int bad;

	if((x = index(fs, dp)) != nil)
		return idxfind(fs, x, dp, name, len, fb, off, prev);
	for(*fb = 0; *fb < dp->d.length / Hbsize; (*fb)++){
		b = hmread(fs, hbmap(fs, dp, *fb), Kdir);
		*off = find(b->data, Hcontents, name, len, prev, &bad);
		if(bad)
			dirbad(fs, dp, b);
		if(*off >= 0)
			return b;
		brelse(b);
	}
	return nil;
}

static void
isdir(Hinode *dp)
{
	if((dp->d.mode & DMDIR) == 0)
		error(Enotdir);
}

/* One that can have entries added: removed, it'll be freed with them in it. */
static void
livedir(Hinode *dp)
{
	isdir(dp);
	if(dp->removed)
		error(Enonexist);
}

int
hdirnext(Hfs *fs, Hinode *dp, u64 *off, Hdirent *e)
{
	Buf *b;
	u64 fb;
	int bo, rl;

	isdir(dp);
	while(*off < dp->d.length){
		if(dp->d.flags & Finline){
			if(rec(dp->d.map, dp->d.length, *off, e, &rl) < 0)
				dirbad(fs, dp, nil);
			e->at = *off;
			*off += rl;
			if(e->ino != 0)
				return 1;
			continue;
		}
		fb = *off / Hbsize;
		bo = *off % Hbsize;
		if(bo >= Hcontents){
			*off = (fb+1) * Hbsize;
			continue;
		}
		b = hmread(fs, hbmap(fs, dp, fb), Kdir);
		if(rec(b->data, Hcontents, bo, e, &rl) < 0)
			dirbad(fs, dp, b);
		brelse(b);
		e->at = *off;
		*off += rl;
		if(e->ino != 0)
			return 1;
	}
	return 0;
}

u64
hlookup(Hfs *fs, Hinode *dp, char *name, int len)
{
	Buf *b;
	u64 fb, ino;
	int off, prev, bad;

	isdir(dp);
	if(dp->d.flags & Finline){
		off = find(dp->d.map, dp->d.length, name, len, &prev, &bad);
		if(bad)
			dirbad(fs, dp, nil);
		return off < 0 ? 0 : hg64(dp->d.map + off);
	}
	if((b = blkfind(fs, dp, name, len, &fb, &off, &prev)) == nil)
		return 0;
	ino = hg64(b->data + off);
	brelse(b);
	return ino;
}

int
hdirempty(Hfs *fs, Hinode *dp)
{
	Hdirent e;
	u64 off;

	off = 0;
	return !hdirnext(fs, dp, &off, &e);
}

void
hcheckname(char *name, int len)
{
	int i;

	if(len > Hmaxname)
		error(Etoolong);
	if(len == 0 || (len == 1 && name[0] == '.') || (len == 2 && name[0] == '.' && name[1] == '.'))
		error(Ebadname);
	for(i = 0; i < len; i++)
		if(name[i] == '/' || (uchar)name[i] < ' ' || name[i] == 0x7F)
			error(Ebadname);
}

/* A directory inline no longer: its records moved to a block of their own. */
static void
dirblock(Hfs *fs, Hinode *dp)
{
	hunline(fs, dp);
	hiupdate(fs, dp);
}

void
hdiradd(Hfs *fs, Hinode *dp, char *name, int len, u64 ino, int type)
{
	Hidx *x;
	Buf *b;
	u64 fb, blk;
	int need, bad, at;

	hwritable(fs);
	livedir(dp);
	need = hrecsize(len);
	if(dp->d.flags & Finline){
		if(fit(dp->d.map, dp->d.length, need, ino, name, len, type, &at, &bad))
			goto done;
		if(bad)
			dirbad(fs, dp, nil);
		if(dp->d.length + need <= Hinline){
			putrec(dp->d.map + dp->d.length, ino, need, name, len, type);
			dp->d.length += need;
			goto done;
		}
		dirblock(fs, dp);
	}
	x = index(fs, dp);
	for(fb = 0; fb < dp->d.length / Hbsize; fb++){
		if(x != nil && x->room[fb] < need)
			continue;
		b = hmread(fs, hbmap(fs, dp, fb), Kdir);
		if(fit(b->data, Hcontents, need, ino, name, len, type, &at, &bad))
			goto put;
		if(bad)
			dirbad(fs, dp, b);
		brelse(b);
	}
	blk = hgrow(fs, dp, 1, 0);
	b = hmget(fs, blk);
	putrec(b->data, ino, Hcontents, name, len, type);
	at = 0;
	dp->d.length += Hbsize;
put:
	dp->d.vers++;
	idxchanged(x, dp, crc32c(0, name, len), fb*Hbsize + at, 1, b->data);
	hmdirty(fs, b, Kdir);
	goto times;
done:
	dp->d.vers++;
times:
	dp->d.mtime = dp->d.ctime = nsec();
	hiupdate(fs, dp);
}

/* the record at off in an inline directory, taken out */
static void
inldel(Hinode *dp, int off)
{
	int rl;

	rl = hg16(dp->d.map+off+8);
	memmove(dp->d.map+off, dp->d.map+off+rl, dp->d.length - (off+rl));
	dp->d.length -= rl;
	memset(dp->d.map + dp->d.length, 0, Hinline - dp->d.length);
	dp->d.vers++;
}

/* and in block fb of one of blocks, held in b: joined to the record before, at prev, or left free */
static void
blkdel(Hfs *fs, Hinode *dp, Buf *b, u64 fb, int off, int prev)
{
	Hidx *x;
	u32 hash;
	int rl, i;

	hash = crc32c(0, b->data+off+Hdirhdr, b->data[off+10]);
	rl = hg16(b->data+off+8);
	if(prev >= 0){
		hp16(b->data+prev+8, hg16(b->data+prev+8) + rl);
		memset(b->data+off, 0, rl);
	}else
		putrec(b->data+off, 0, rl, "", 0, 0);
	/* not index(), which may read: the block is held */
	x = nil;
	for(i = 0; i < Hnidx; i++)
		if(fs->idx[i].ino == dp->d.ino && fs->idx[i].gen == dp->d.gen && fs->idx[i].vers == dp->d.vers &&
		   fs->idx[i].v != nil)
			x = &fs->idx[i];
	dp->d.vers++;
	idxchanged(x, dp, hash, fb*Hbsize + off, 0, b->data);
	hmdirty(fs, b, Kdir);
}

static void
deltimes(Hfs *fs, Hinode *dp)
{
	dp->d.mtime = dp->d.ctime = nsec();
	hiupdate(fs, dp);
}

/* the entry at at, as hdirnext said */
void
hdirdelat(Hfs *fs, Hinode *dp, u64 at)
{
	Hdirent e;
	Buf *b;
	int off, rl, prev;

	hwritable(fs);
	isdir(dp);
	if(dp->d.flags & Finline){
		inldel(dp, at);
		deltimes(fs, dp);
		return;
	}
	b = hmread(fs, hbmap(fs, dp, at / Hbsize), Kdir);
	prev = -1;
	for(off = 0; off < (int)(at % Hbsize); off += rl){
		if(rec(b->data, Hcontents, off, &e, &rl) < 0)
			dirbad(fs, dp, b);
		prev = off;
	}
	blkdel(fs, dp, b, at / Hbsize, off, prev);
	deltimes(fs, dp);
}

void
hdirdel(Hfs *fs, Hinode *dp, char *name, int len)
{
	Buf *b;
	u64 fb;
	int off, prev, bad;

	hwritable(fs);
	isdir(dp);
	if(dp->d.flags & Finline){
		off = find(dp->d.map, dp->d.length, name, len, &prev, &bad);
		if(bad)
			dirbad(fs, dp, nil);
		if(off < 0)
			error(Enonexist);
		inldel(dp, off);
		deltimes(fs, dp);
		return;
	}
	if((b = blkfind(fs, dp, name, len, &fb, &off, &prev)) == nil)
		error(Enonexist);
	blkdel(fs, dp, b, fb, off, prev);
	deltimes(fs, dp);
}

Hinode*
hcreate(Hfs *fs, Hinode *dp, char *name, u32 mode, u32 uid)
{
	Hinode *volatile ip;
	Hdinode d;
	u64 ino, now;
	int len;
	volatile int tries;

	hwritable(fs);
	livedir(dp);
	len = strlen(name);
	hcheckname(name, len);
	if(hlookup(fs, dp, name, len) != 0)
		error(Eexist);
	tries = 0;
again:
	htxbegin(fs);
	if(waserror()){
		htxerr(fs);
		if(!tries && htxretry(fs)){
			tries = 1;
			goto again;
		}
		nexterror();
	}
	ino = hialloc(fs);
	ip = nil;
	if(waserror()){
		/* give the inode back: hiput frees a removed one's slot */
		if(ip != nil){
			ip->removed = 1;
			hiput(fs, ip);
		}else{
			if(waserror())
				hfail(fs);
			hifree(fs, ino);
			poperror();
		}
		nexterror();
	}
	ip = higet1(fs, ino, 1);
	d = ip->d;
	now = nsec();
	memset(&ip->d, 0, sizeof ip->d);
	ip->d.ino = ino;
	ip->d.gen = d.gen + 1;
	ip->d.mode = mode & (DMDIR|DMAPPEND|DMEXCL|0777);
	ip->d.flags = Fused|Finline;
	ip->d.uid = ip->d.muid = uid;
	ip->d.parent = dp->d.ino;
	ip->d.atime = ip->d.mtime = ip->d.ctime = ip->d.btime = now;
	ip->extloaded = 1;
	hiupdate(fs, ip);
	hdiradd(fs, dp, name, len, ino, (mode & DMDIR) ? Tdir : Tfile);
	poperror();
	poperror();
	htxend(fs);
	return ip;
}

void
hremove(Hfs *fs, Hinode *dp, char *name)
{
	Hinode *ip;
	u64 ino;
	int len;

	hwritable(fs);
	isdir(dp);
	len = strlen(name);
	ino = hlookup(fs, dp, name, len);
	if(ino == 0)
		error(Enonexist);
	ip = higet(fs, ino);
	htxbegin(fs);
	if(waserror()){
		htxerr(fs);
		hiput(fs, ip);
		nexterror();
	}
	if((ip->d.mode & DMDIR) && !hdirempty(fs, ip))
		error(Enotempty);
	hdirdel(fs, dp, name, len);
	ip->removed = 1;
	if(ip->ref > 1){
		/* open: freed when it's closed, or if the machine stops before that, at the next mount */
		ip->d.flags |= Forphan;
		ip->d.onext = fs->sb.orphan;
		fs->sb.orphan = ino;
		fs->sbdirty = 1;
		hiupdate(fs, ip);
	}
	poperror();
	hiput(fs, ip);		/* in this operation, if it was the last reference */
	htxend(fs);
}

void
hrename(Hfs *fs, Hinode *dp, char *old, char *new)
{
	Hinode *ip;
	u64 ino;
	int olen, nlen;
	volatile int tries;

	hwritable(fs);
	livedir(dp);
	olen = strlen(old);
	nlen = strlen(new);
	hcheckname(new, nlen);
	ino = hlookup(fs, dp, old, olen);
	if(ino == 0)
		error(Enonexist);
	if(olen == nlen && memcmp(old, new, olen) == 0)
		return;
	if(hlookup(fs, dp, new, nlen) != 0)
		error(Eexist);
	ip = higet(fs, ino);
	tries = 0;
again:
	htxbegin(fs);
	if(waserror()){
		htxerr(fs);
		if(!tries){
			/* the retry's commit may fail too: ip is let go all the same */
			if(waserror()){
				hiput(fs, ip);
				nexterror();
			}
			if(htxretry(fs)){
				poperror();
				tries = 1;
				goto again;
			}
			poperror();
		}
		hiput(fs, ip);
		nexterror();
	}
	hdiradd(fs, dp, new, nlen, ino, (ip->d.mode & DMDIR) ? Tdir : Tfile);
	if(waserror())
		hfail(fs);
	hdirdel(fs, dp, old, olen);
	poperror();
	ip->d.ctime = nsec();
	hiupdate(fs, ip);
	poperror();
	htxend(fs);
	hiput(fs, ip);
}

/*
 * The name table: Hnameper names a block, in the order they were added,
 * never removed. A record whose first byte is 0 ends the table.
 */
u32
hnameid(Hfs *fs, char *name)
{
	Hinode *f;
	Buf *b;
	u64 fb, blk;
	int i, len;
	uchar *r;

	len = strlen(name);
	if(len == 0 || len >= Hnamesz)
		error(Etoolong);
	f = fs->namesf;
	for(fb = 0; fb < f->d.length / Hbsize; fb++){
		b = hmread(fs, hbmap(fs, f, fb), Knames);
		for(i = 0; i < Hnameper; i++){
			r = b->data + i*Hnamesz;
			if(r[0] == 0){
				if(fs->rdonly || fs->broken){
					brelse(b);
					hwritable(fs);
				}
				memmove(r, name, len);
				hmdirty(fs, b, Knames);
				return fb*Hnameper + i;
			}
			if(strncmp((char*)r, name, Hnamesz) == 0){
				brelse(b);
				return fb*Hnameper + i;
			}
		}
		brelse(b);
	}
	blk = hgrow(fs, f, 1, 0);
	b = hmget(fs, blk);
	memmove(b->data, name, len);
	hmdirty(fs, b, Knames);
	f->d.length += Hbsize;
	hiupdate(fs, f);
	return fb*Hnameper;
}

void
hnameof(Hfs *fs, u32 id, char name[Hnamesz])
{
	Buf *b;
	u64 fb;

	fb = id / Hnameper;
	memset(name, 0, Hnamesz);
	if(fb >= fs->namesf->d.length / Hbsize){
		memmove(name, "?", 1);
		return;
	}
	b = hmread(fs, hbmap(fs, fs->namesf, fb), Knames);
	memmove(name, b->data + (id % Hnameper)*Hnamesz, Hnamesz-1);
	brelse(b);
	if(name[0] == 0)
		memmove(name, "?", 1);
}
