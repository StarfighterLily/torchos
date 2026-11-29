/*
 * inode.c: inodes in memory, their extents, and reading and writing the
 * data they hold (docs/storage.md, "An inode").
 *
 * An inode in use is read from the table once and kept, counted, on
 * Hfs.inodes; every change is written back to the table at once
 * (hiupdate), so the table block is always as current as the cache.
 * Its extents are loaded into an array when first needed, inline and
 * spilled ones alike; a change marks the first extent changed, and
 * hiupdate writes the extent blocks from there on.
 *
 * A file's bytes past its length, to the end of its last block, are
 * zeroed when it grows (after a crash they may not be zero), so growing
 * it never shows old data.
 */
#include "hearthsys.h"
#include "hearth.h"

static uchar zero[1];

static void	trunc1(Hfs*, Hinode*, u64);

int
hdatakind(Hinode *ip)
{
	return (ip->d.mode & DMDIR) ? Kdir : Kdata;
}

/* Read slot ino of the table; a free slot is unpacked too (flags 0). */
static void
slotread(Hfs *fs, u64 ino, Hdinode *d)
{
	Buf *b;
	u64 blk;

	if(ino == 0 || ino >= fs->inotab.d.length / Hinosize)
		errorf("hearth: no inode %llu", ino);
	blk = hbmap(fs, &fs->inotab, ino / Hinoperblk);
	b = hmread(fs, blk, Kinode);
	if(hinodeunpack(d, b->data + (ino % Hinoperblk)*Hinosize, ino) < 0){
		brelse(b);
		hbad(fs, blk);
	}
	brelse(b);
}

void
hslotwrite(Hfs *fs, Hdinode *d, u64 ino)
{
	Buf *b;

	b = hmread(fs, hbmap(fs, &fs->inotab, ino / Hinoperblk), Kinode);
	hinodepack(b->data + (ino % Hinoperblk)*Hinosize, d);
	hmdirty(fs, b, Kinode);
}

/* The inode, in use or (free) not: for hcreate. */
Hinode*
higet1(Hfs *fs, u64 ino, int free)
{
	Hinode *ip;
	Hdinode d;

	if(ino == Iinotab)
		return &fs->inotab;
	for(ip = fs->inodes; ip != nil; ip = ip->link)
		if(ip->d.ino == ino){
			if(free || ip->removed)
				errorf("hearth: inode %llu %s", ino, free ? "in use" : "not in use");
			ip->ref++;
			return ip;
		}
	slotread(fs, ino, &d);
	if(((d.flags & Fused) != 0) == free)
		errorf("hearth: inode %llu %s", ino, free ? "in use" : "not in use");
	if(!free && hinodevalid(&d) < 0)
		errorf("hearth: bad inode %llu", ino);	/* its CRC is right: it was written so */
	ip = malloc(sizeof *ip);
	if(ip == nil)
		error(Enomem);
	memset(ip, 0, sizeof *ip);
	ip->d = d;
	ip->ref = 1;
	ip->extdirty = -1;
	ip->link = fs->inodes;
	fs->inodes = ip;
	return ip;
}

Hinode*
hiopen(Hfs *fs, u64 ino, u32 gen)
{
	Hinode *ip;
	Hdinode d;

	/* the special files have no names; the root is a directory like any other */
	if((ino < Ifirst && ino != Iroot) || ino >= fs->inotab.d.length / Hinosize)
		return nil;
	for(ip = fs->inodes; ip != nil; ip = ip->link)
		if(ip->d.ino == ino){
			if(ip->removed || ip->d.gen != gen)
				return nil;
			ip->ref++;
			return ip;
		}
	slotread(fs, ino, &d);
	if((d.flags & Fused) == 0 || d.gen != gen)
		return nil;
	return higet(fs, ino);
}

Hinode*
higet(Hfs *fs, u64 ino)
{
	return higet1(fs, ino, 0);
}

static void
idrop(Hfs *fs, Hinode *ip)
{
	Hinode **l;

	for(l = &fs->inodes; *l != nil; l = &(*l)->link)
		if(*l == ip){
			*l = ip->link;
			break;
		}
	free(ip->ext);
	free(ip->xblk);
	free(ip);
}

/* Out of the superblock's list of files removed while open, in the transaction that frees it. */
static void
unorphan(Hfs *fs, Hinode *ip)
{
	Hinode *p;

	if((ip->d.flags & Forphan) == 0)
		return;
	if(fs->sb.orphan == ip->d.ino){
		fs->sb.orphan = ip->d.onext;
		fs->sbdirty = 1;
		return;
	}
	/* the one before it was removed after it, and is open still: it's here */
	for(p = fs->inodes; p != nil; p = p->link)
		if((p->d.flags & Forphan) && p->d.onext == ip->d.ino){
			p->d.onext = ip->d.onext;
			hiupdate(fs, p);
			return;
		}
}

/*
 * Free a removed inode's blocks and its slot. Called with the last
 * reference gone; if it fails, the file system is broken (its running
 * transaction is never written, so a mount puts it back as of the last
 * commit) and the inode is let go all the same.
 */
static void
reclaim(Hfs *fs, Hinode *ip)
{
	Hdinode d;
	u64 ino;
	u32 gen;

	htxbegin(fs);
	if(waserror()){
		fs->broken = 1;
		htxend(fs);
		nexterror();
	}
	ino = ip->d.ino;
	gen = ip->d.gen;
	unorphan(fs, ip);
	if((ip->d.flags & Finline) == 0)
		trunc1(fs, ip, 0);	/* its blocks and extent blocks */
	memset(&d, 0, sizeof d);
	d.gen = gen;
	hslotwrite(fs, &d, ino);
	hifree(fs, ino);
	poperror();
	htxend(fs);
}

void
hiput(Hfs *fs, Hinode *ip)
{
	if(ip == nil || ip == &fs->inotab)
		return;
	if(--ip->ref > 0)
		return;
	if(ip->removed && !fs->rdonly){
		if(waserror()){
			print("hearth: inode %llu not freed: %s\n", ip->d.ino, herrstr());
			idrop(fs, ip);
			return;
		}
		reclaim(fs, ip);
		poperror();
	}
	idrop(fs, ip);
}

/* Room for one more extent. */
void
hextroom(Hinode *ip)
{
	Hext *e;
	int n;

	if(ip->next < ip->maxext)
		return;
	n = ip->maxext ? ip->maxext*2 : Hnext;
	e = malloc(n * sizeof *e);
	if(e == nil)
		error(Enomem);
	memmove(e, ip->ext, ip->next * sizeof *e);
	free(ip->ext);
	ip->ext = e;
	ip->maxext = n;
}

void
hxblkroom(Hinode *ip, int want)
{
	u64 *x;
	int n;

	if(want <= ip->maxxblk)
		return;
	n = ip->maxxblk ? ip->maxxblk*2 : 4;
	while(n < want)
		n *= 2;
	x = malloc(n * sizeof *x);
	if(x == nil)
		error(Enomem);
	memmove(x, ip->xblk, ip->nxblk * sizeof *x);
	free(ip->xblk);
	ip->xblk = x;
	ip->maxxblk = n;
}

static void
addext(Hfs *fs, Hinode *ip, Hext *e)
{
	if(e->len == 0 || e->start < fs->dstart || e->start + e->len > fs->sb.nblock - 1)
		errorf("hearth: inode %llu: bad extent %llu+%u", ip->d.ino, e->start, e->len);
	hextroom(ip);
	ip->ext[ip->next++] = *e;
	ip->nblk += e->len;
}

void
hiextload(Hfs *fs, Hinode *ip)
{
	Buf *b;
	Hext e;
	u64 x;
	int i, n;

	if(ip->extloaded)
		return;
	if(ip->d.flags & Finline){
		if(ip->d.length > Hinline || ip->d.extblk != 0)
			errorf("hearth: inode %llu: bad inline data", ip->d.ino);
		ip->extloaded = 1;
		return;
	}
	ip->next = 0;
	ip->nblk = 0;
	ip->nxblk = 0;
	ip->xhint = 0;
	ip->xat = 0;
	if(waserror()){
		ip->next = 0;
		ip->nblk = 0;
		ip->nxblk = 0;
		nexterror();
	}
	for(i = 0; i < Hnext; i++){
		hextunpack(&e, ip->d.map + i*8);
		if(e.len == 0)
			break;
		addext(fs, ip, &e);
	}
	n = 0;
	for(x = ip->d.extblk; x != 0; ){
		if(i < Hnext || ++n > (int)(fs->sb.nblock / Hextper + 1))
			errorf("hearth: inode %llu: bad extent chain at %llu", ip->d.ino, x);
		hxblkroom(ip, ip->nxblk+1);
		ip->xblk[ip->nxblk++] = x;
		b = hmread(fs, x, Kext);
		if(waserror()){
			brelse(b);
			nexterror();
		}
		for(i = 0; i < Hextper; i++){
			hextunpack(&e, b->data + 8 + i*8);
			if(e.len == 0)
				break;
			addext(fs, ip, &e);
		}
		x = hg64(b->data);
		poperror();
		brelse(b);
		if(i < Hextper && x != 0)
			errorf("hearth: inode %llu: bad extent chain at %llu", ip->d.ino, x);
	}
	poperror();
	ip->extloaded = 1;
}

/*
 * Write the extents back: the first Hnext into the inode, the rest into
 * extent blocks, as many as they need (more allocated, the spare freed),
 * those from the first changed on written.
 */
static void
extwrite(Hfs *fs, Hinode *ip)
{
	Buf *b;
	Hext none;
	u64 goal;
	u32 got;
	int i, k, need, from, old;

	if(ip->extdirty < 0)
		return;
	if(ip->d.flags & Finline){
		ip->extdirty = -1;
		return;
	}
	memset(ip->d.map, 0, Hinline);
	for(i = 0; i < ip->next && i < Hnext; i++)
		hextpack(ip->d.map + i*8, &ip->ext[i]);
	need = ip->next > Hnext ? (ip->next - Hnext + Hextper - 1) / Hextper : 0;
	old = ip->nxblk;
	hxblkroom(ip, need);
	while(ip->nxblk < need){
		goal = ip->nxblk ? ip->xblk[ip->nxblk-1] + 1 : ip->next ? ip->ext[0].start : 0;
		ip->xblk[ip->nxblk] = hballoc(fs, goal, 1, &got);
		ip->nxblk++;
	}
	/*
	 * From the block before the first changed extent's, whose next
	 * pointer changes if that's a block hgrow just got; and the new last
	 * one, if there are fewer now.
	 */
	from = ip->extdirty >= Hnext ? (ip->extdirty - Hnext) / Hextper : 0;
	if(from > 0)
		from--;
	if(need < old && need > 0 && from > need-1)
		from = need-1;
	memset(&none, 0, sizeof none);
	for(k = from; k < need; k++){
		b = hmget(fs, ip->xblk[k]);
		hp64(b->data, k+1 < need ? ip->xblk[k+1] : 0);
		for(i = 0; i < Hextper; i++){
			int x = Hnext + k*Hextper + i;
			hextpack(b->data + 8 + i*8, x < ip->next ? &ip->ext[x] : &none);
		}
		hmdirty(fs, b, Kext);
	}
	ip->d.extblk = need ? ip->xblk[0] : 0;
	while(ip->nxblk > need){
		ip->nxblk--;
		hbfree(fs, ip->xblk[ip->nxblk], 1);
	}
	ip->extdirty = -1;
}

void
hiupdate(Hfs *fs, Hinode *ip)
{
	hwritable(fs);
	extwrite(fs, ip);
	if(ip == &fs->inotab){
		fs->sb.inotab = ip->d;
		fs->sbdirty = 1;
		return;
	}
	hslotwrite(fs, &ip->d, ip->d.ino);
}

/* the disk block of the file's block fb, and how many of the file's follow it there */
static u64
maprun(Hfs *fs, Hinode *ip, u64 fb, u64 *run)
{
	u64 at;
	int i;

	hiextload(fs, ip);
	i = 0;
	at = 0;
	/* from where the last was found: only the end of the list changes, and shrink forgets this */
	if(ip->xhint < ip->next && fb >= ip->xat){
		i = ip->xhint;
		at = ip->xat;
	}
	for(; i < ip->next; i++){
		if(fb < at + ip->ext[i].len){
			ip->xhint = i;
			ip->xat = at;
			*run = ip->ext[i].len - (fb - at);
			return ip->ext[i].start + (fb - at);
		}
		at += ip->ext[i].len;
	}
	errorf("hearth: inode %llu has no block %llu", ip->d.ino, fb);
}

u64
hbmap(Hfs *fs, Hinode *ip, u64 fb)
{
	u64 run;

	return maprun(fs, ip, fb, &run);
}

u64
hahead(Hfs *fs, Hinode *ip, u64 fb, u64 n)
{
	u64 blk, run;

	blk = maprun(fs, ip, fb, &run);
	if(n > run)
		n = run;
	if(n > Hahead)
		n = Hahead;
	if(n > 1)
		bahead(fs->dev, blk, n);
	return n;
}

static void
changed(Hinode *ip, int i)
{
	if(ip->extdirty < 0 || i < ip->extdirty)
		ip->extdirty = i;
}

/* Give back the extent block hgrow got for an extent that didn't come. */
static void
unreserve(Hfs *fs, Hinode *ip)
{
	ip->nxblk--;
	hbfree(fs, ip->xblk[ip->nxblk], 1);
}

/*
 * n more blocks at the end of a file of blocks, as few extents as the
 * free space allows, near its last block; zeroed on the disk if zero.
 * Blocks it got before running out stay the file's. The caller writes
 * the inode (hiupdate). Memory, and the extent block a new extent may
 * need, are got before the blocks, so running out of either is noticed
 * before anything changes and hiupdate never needs to allocate.
 */
u64
hgrow(Hfs *fs, Hinode *ip, u32 n, int zero)
{
	Hext e, *l;
	Buf *b;
	u64 goal, first, s;
	u32 got, i;
	int firstset, reserved;

	hwritable(fs);
	hiextload(fs, ip);
	if(ip->d.flags & Finline)
		errorf("hearth: inode %llu is inline", ip->d.ino);
	first = 0;
	firstset = 0;
	while(n > 0){
		hextroom(ip);
		hxblkroom(ip, ip->nxblk+1);
		l = ip->next ? &ip->ext[ip->next-1] : nil;
		goal = l ? l->start + l->len : fs->bgoal;
		reserved = 0;
		if(ip->next >= Hnext + ip->nxblk*Hextper){
			ip->xblk[ip->nxblk] = hballoc(fs, ip->nxblk ? ip->xblk[ip->nxblk-1]+1 : goal, 1, &got);
			ip->nxblk++;
			reserved = 1;
		}
		if(waserror()){
			if(reserved)
				unreserve(fs, ip);
			nexterror();
		}
		s = hballoc(fs, goal, n < Hextmax ? n : Hextmax, &got);
		poperror();
		if(!firstset){
			first = s;
			firstset = 1;
		}
		if(l != nil && s == l->start + l->len && l->len + got <= Hextmax){
			l->len += got;
			ip->nblk += got;
			changed(ip, ip->next-1);
			if(reserved)
				unreserve(fs, ip);
		}else{
			e.start = s;
			e.len = got;
			ip->ext[ip->next++] = e;
			ip->nblk += got;
			changed(ip, ip->next-1);
		}
		if(zero)
			for(i = 0; i < got; i++){
				b = bget(fs->dev, s+i);
				memset(b->data, 0, Hbsize);
				hddirty(fs, b);
			}
		n -= got;
	}
	return first;
}

/* Give back the file's blocks from block keep on. */
static void
shrink(Hfs *fs, Hinode *ip, u64 keep)
{
	Hext *l;
	u32 n;

	hiextload(fs, ip);
	ip->xhint = 0;
	ip->xat = 0;
	while(ip->nblk > keep){
		l = &ip->ext[ip->next-1];
		n = l->len;
		if(ip->nblk - n < keep)
			n = ip->nblk - keep;
		hbfree(fs, l->start + l->len - n, n);
		l->len -= n;
		ip->nblk -= n;
		if(l->len == 0)
			ip->next--;
		changed(ip, ip->next ? ip->next-1 : 0);
	}
}

long
hread(Hfs *fs, Hinode *ip, void *buf, long n, u64 off)
{
	Buf *b;
	uchar *p;
	u64 fb, last, want;
	long k, done;
	u32 bo;
	int inorder;

	if(n < 0)
		error(Ebadarg);
	if(off >= ip->d.length)
		return 0;
	if((u64)n > ip->d.length - off)
		n = ip->d.length - off;
	p = buf;
	if(ip->d.flags & Finline){
		memmove(p, ip->d.map + off, n);
		return n;
	}
	last = (ip->d.length - 1) / Hbsize;
	for(done = 0; done < n; done += k){
		fb = (off + done) / Hbsize;
		bo = (off + done) % Hbsize;
		k = Hbsize - bo;
		if(k > n - done)
			k = n - done;
		/* what this read wants, at once; and if the file's being read in order, more */
		inorder = fb == ip->ranext || fb + 1 == ip->ranext;
		if(!inorder || fb >= ip->raend){
			want = (bo + (n - done) + Hbsize - 1) / Hbsize;
			if(inorder && want < Hahead)
				want = Hahead;
			if(want > last - fb + 1)
				want = last - fb + 1;
			ip->raend = fb + hahead(fs, ip, fb, want);
		}
		ip->ranext = fb + 1;
		b = bread(fs->dev, hbmap(fs, ip, fb));
		memmove(p + done, b->data + bo, k);
		brelse(b);
	}
	return n;
}

/*
 * Inline no longer: the data moved to a block of its own, written (a
 * directory's records with the free space after them as a record, the
 * block sealed). If that fails, the block is given back and the inode is
 * inline as it was. The caller writes the inode.
 */
void
hunline(Hfs *fs, Hinode *ip)
{
	uchar tmp[Hinline];
	Buf *b;
	u64 blk, len;
	int dir;

	dir = (ip->d.mode & DMDIR) != 0;
	len = ip->d.length;
	memmove(tmp, ip->d.map, Hinline);
	ip->d.flags &= ~Finline;
	memset(ip->d.map, 0, Hinline);
	ip->next = 0;
	ip->nblk = 0;
	ip->extloaded = 1;
	if(waserror()){
		if(waserror())
			hfail(fs);
		shrink(fs, ip, 0);
		poperror();
		ip->d.flags |= Finline;
		memmove(ip->d.map, tmp, Hinline);
		ip->d.length = len;
		ip->next = 0;
		ip->nblk = 0;
		ip->extdirty = -1;
		nexterror();
	}
	blk = hgrow(fs, ip, 1, 0);
	b = dir ? hmget(fs, blk) : bget(fs->dev, blk);
	memset(b->data, 0, Hbsize);
	memmove(b->data, tmp, len);
	if(dir){
		hp16(b->data + len + 8, Hcontents - len);	/* inode 0: free */
		hmdirty(fs, b, Kdir);
	}else
		hddirty(fs, b);
	poperror();
	if(dir)
		ip->d.length = Hbsize;
}

/*
 * After a write that failed: the blocks past the length go, and a file
 * left with none is inline again. Then the inode says what's there.
 */
static void
settle(Hfs *fs, Hinode *ip)
{
	if((ip->d.flags & Finline) == 0){
		shrink(fs, ip, (ip->d.length + Hbsize - 1) / Hbsize);
		if(ip->nblk == 0 && (ip->d.mode & DMDIR) == 0){
			extwrite(fs, ip);	/* frees the extent blocks */
			ip->d.flags |= Finline;
			memset(ip->d.map, 0, Hinline);
			ip->next = 0;
		}
	}
	hiupdate(fs, ip);
}

/*
 * The write, any length past the end: blocks are got first, all of
 * them, so a write either has room or fails having changed nothing
 * (but perhaps moved inline data to a block).
 */
static long
write1(Hfs *fs, Hinode *ip, uchar *p, long n, u64 off)
{
	Buf *b;
	u64 end, fb, need, oldnblk, blk;
	long k, done;
	u32 bo;

	if(n == 0)
		return 0;	/* not even past the end: nothing changes */
	end = off + n;
	if(end < off || end > (u64)1<<52)
		error(Efbig);
	if(ip->d.flags & Finline){
		if(end <= Hinline){
			memmove(ip->d.map + off, p, n);
			if(end > ip->d.length)
				ip->d.length = end;
			return n;
		}
		hunline(fs, ip);
		hiupdate(fs, ip);
	}
	hiextload(fs, ip);
	oldnblk = ip->nblk;
	need = (end + Hbsize - 1) / Hbsize;
	if(need > oldnblk){
		if(waserror()){
			if(waserror())
				hfail(fs);
			settle(fs, ip);
			poperror();
			nexterror();
		}
		while(ip->nblk < need)
			hgrow(fs, ip, need - ip->nblk > Hextmax ? Hextmax : need - ip->nblk, 0);
		poperror();
		/* the gap between the old end and this write, in blocks of its own */
		for(fb = oldnblk; fb < off / Hbsize; fb++){
			b = bget(fs->dev, hbmap(fs, ip, fb));
			memset(b->data, 0, Hbsize);
			hddirty(fs, b);
		}
	}
	/*
	 * Growing: the old last block past the old length is zeroed, not
	 * trusted to be. A crash can leave there what a write that never
	 * committed put (ordered data goes home first), as ext4 zeroes it too.
	 */
	if(end > ip->d.length && ip->d.length % Hbsize != 0 && ip->d.length / Hbsize < oldnblk){
		b = bread(fs->dev, hbmap(fs, ip, ip->d.length / Hbsize));
		bo = ip->d.length % Hbsize;
		memset(b->data + bo, 0, Hbsize - bo);
		hddirty(fs, b);
	}
	for(done = 0; done < n; done += k){
		fb = (off + done) / Hbsize;
		bo = (off + done) % Hbsize;
		k = Hbsize - bo;
		if(k > n - done)
			k = n - done;
		blk = hbmap(fs, ip, fb);
		if(fb >= oldnblk){
			b = bget(fs->dev, blk);
			memset(b->data, 0, Hbsize);
		}else if(k == Hbsize)
			b = bget(fs->dev, blk);
		else
			b = bread(fs->dev, blk);
		memmove(b->data + bo, p + done, k);
		hddirty(fs, b);
		if(off + done + k > ip->d.length)
			ip->d.length = off + done + k;
	}
	return n;
}

long
hwrite(Hfs *fs, Hinode *ip, void *buf, long n, u64 off)
{
	volatile int tries;
	long r;

	if(n < 0)
		error(Ebadarg);
	hwritable(fs);
	if(ip->d.mode & DMDIR)
		error(Eisdir);
	if(ip->d.mode & DMAPPEND)
		off = ip->d.length;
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
	if(waserror()){
		/* what got written stays, and the inode says so */
		if(waserror())
			hfail(fs);
		settle(fs, ip);
		poperror();
		nexterror();
	}
	r = write1(fs, ip, buf, n, off);
	poperror();
	ip->d.vers++;
	ip->d.mtime = ip->d.ctime = nsec();
	hiupdate(fs, ip);
	poperror();
	htxend(fs);
	return r;
}

/*
 * A new length: longer is zeros (written, as there are no holes: a zero
 * written as the last byte gets every block first, and those between
 * are zeroed); shorter gives back the blocks past it and zeros the rest
 * of the last. Length 0 puts the data inline again.
 */
static void
trunc1(Hfs *fs, Hinode *ip, u64 len)
{
	Buf *b;
	u32 bo;

	if(len > ip->d.length)
		write1(fs, ip, zero, 1, len-1);
	else if(ip->d.flags & Finline){
		memset(ip->d.map + len, 0, Hinline - len);
		ip->d.length = len;
	}else{
		if(waserror())
			hfail(fs);
		shrink(fs, ip, (len + Hbsize - 1) / Hbsize);
		ip->d.length = len;
		bo = len % Hbsize;
		if(bo != 0){
			b = bread(fs->dev, hbmap(fs, ip, len / Hbsize));
			memset(b->data + bo, 0, Hbsize - bo);
			hddirty(fs, b);
		}
		if(len == 0){
			extwrite(fs, ip);	/* frees the extent blocks */
			ip->d.flags |= Finline;
			memset(ip->d.map, 0, Hinline);
			ip->next = 0;
		}
		poperror();
	}
	ip->d.vers++;
	ip->d.mtime = ip->d.ctime = nsec();
	hiupdate(fs, ip);
}

void
htrunc(Hfs *fs, Hinode *ip, u64 len)
{
	volatile int tries;

	hwritable(fs);
	if(ip->d.mode & DMDIR)
		error(Eisdir);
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
	trunc1(fs, ip, len);
	poperror();
	htxend(fs);
}
