/*
 * dir.c: directories, creating and removing files, and the name table
 * (docs/storage.md, "Directories", "Byte by byte").
 *
 * A directory's records tile its area: the inline data (length bytes) or
 * each block's Hcontents bytes. A record with inode 0 is free space; a
 * live record may have room after its name, which a new entry can take.
 * Lookups read every record: the in-memory hash index for directories
 * of more than a block (storage.md) is still to come.
 */
#include "hearthsys.h"
#include "hearth.h"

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

/* Room for a record of need bytes: put it there, or 0 if there's none. */
static int
fit(uchar *a, int size, int need, u64 ino, char *name, int len, int type, int *bad)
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
		if(used == 0)
			putrec(a+off, ino, rl, name, len, type);
		else{
			hp16(a+off+8, used);
			putrec(a+off+used, ino, rl-used, name, len, type);
		}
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
	for(fb = 0; fb < dp->d.length / Hbsize; fb++){
		b = hmread(fs, hbmap(fs, dp, fb), Kdir);
		off = find(b->data, Hcontents, name, len, &prev, &bad);
		if(bad)
			dirbad(fs, dp, b);
		ino = off < 0 ? 0 : hg64(b->data + off);
		brelse(b);
		if(ino != 0)
			return ino;
	}
	return 0;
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
	Buf *b;
	u64 fb, blk;
	int need, bad;

	hwritable(fs);
	livedir(dp);
	need = hrecsize(len);
	if(dp->d.flags & Finline){
		if(fit(dp->d.map, dp->d.length, need, ino, name, len, type, &bad))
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
	for(fb = 0; fb < dp->d.length / Hbsize; fb++){
		b = hmread(fs, hbmap(fs, dp, fb), Kdir);
		if(fit(b->data, Hcontents, need, ino, name, len, type, &bad)){
			hmdirty(fs, b, Kdir);
			goto done;
		}
		if(bad)
			dirbad(fs, dp, b);
		brelse(b);
	}
	blk = hgrow(fs, dp, 1, 0);
	b = hmget(fs, blk);
	putrec(b->data, ino, Hcontents, name, len, type);
	hmdirty(fs, b, Kdir);
	dp->d.length += Hbsize;
done:
	dp->d.vers++;
	dp->d.mtime = dp->d.ctime = nsec();
	hiupdate(fs, dp);
}

void
hdirdel(Hfs *fs, Hinode *dp, char *name, int len)
{
	Buf *b;
	u64 fb;
	int off, prev, bad, rl;

	hwritable(fs);
	isdir(dp);
	if(dp->d.flags & Finline){
		off = find(dp->d.map, dp->d.length, name, len, &prev, &bad);
		if(bad)
			dirbad(fs, dp, nil);
		if(off < 0)
			error(Enonexist);
		rl = hg16(dp->d.map+off+8);
		memmove(dp->d.map+off, dp->d.map+off+rl, dp->d.length - (off+rl));
		dp->d.length -= rl;
		memset(dp->d.map + dp->d.length, 0, Hinline - dp->d.length);
		goto done;
	}
	for(fb = 0; fb < dp->d.length / Hbsize; fb++){
		b = hmread(fs, hbmap(fs, dp, fb), Kdir);
		off = find(b->data, Hcontents, name, len, &prev, &bad);
		if(bad)
			dirbad(fs, dp, b);
		if(off < 0){
			brelse(b);
			continue;
		}
		rl = hg16(b->data+off+8);
		if(prev >= 0){
			hp16(b->data+prev+8, hg16(b->data+prev+8) + rl);
			memset(b->data+off, 0, rl);
		}else
			putrec(b->data+off, 0, rl, "", 0, 0);
		hmdirty(fs, b, Kdir);
		goto done;
	}
	error(Enonexist);
done:
	dp->d.vers++;
	dp->d.mtime = dp->d.ctime = nsec();
	hiupdate(fs, dp);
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
