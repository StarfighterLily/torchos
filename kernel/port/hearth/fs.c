/*
 * fs.c: a Hearth file system as a whole: making one, mounting it,
 * writing it back, and the metadata blocks everything else goes through
 * (docs/storage.md, "Hearth").
 *
 * An operation is bracketed by htxbegin and htxend, and its metadata
 * goes out through hmdirty into the journal's running transaction
 * (journal.c), which htxend commits once it's a quarter of the journal;
 * hsync commits it whatever its size, and #H every few seconds.
 */
#include "hearthsys.h"
#include "hearth.h"

noreturn void
hbad(Hfs *fs, u64 no)
{
	USED(fs);
	errorf("hearth: bad block %llu", no);
}

noreturn void
hfail(Hfs *fs)
{
	fs->broken = 1;
	nexterror();
}

void
hwritable(Hfs *fs)
{
	if(fs->rdonly)
		error(Erdonly);
	if(fs->broken)
		error(Ebroken);
}

/*
 * A metadata block: anywhere past the journal (or the superblock and its
 * copy), its trailer right unless it's an inode table block, which has
 * none: each inode there is checked as it's unpacked. The trailer is
 * checked once, when the block comes from the disk (Buf.checked is the
 * kind it was checked as; the cache clears it), as ext4's
 * buffer_verified: a directory is read a record at a time, and a CRC
 * of the block each time would be most of the work.
 */
Buf*
hmread(Hfs *fs, u64 no, int kind)
{
	Buf *b;

	if(no >= fs->sb.nblock || (no < fs->dstart && kind != Ksuper))
		hbad(fs, no);
	b = bread(fs->dev, no);
	if(kind != Kinode && b->checked != kind){
		if(!hsealed(b->data, no, kind)){
			brelse(b);
			hbad(fs, no);
		}
		b->checked = kind;
	}
	return b;
}

Buf*
hmget(Hfs *fs, u64 no)
{
	Buf *b;

	if(no >= fs->sb.nblock || no < fs->dstart)
		hbad(fs, no);
	b = bget(fs->dev, no);
	memset(b->data, 0, Hbsize);
	b->checked = 0;
	return b;
}

/* Changed metadata: sealed, and into the running transaction. */
void
hmdirty(Hfs *fs, Buf *b, int kind)
{
	b->checked = 0;
	if(kind != Kinode){
		hseal(b->data, b->no, kind);
		b->checked = kind;
	}
	hjpin(fs, b);
}

/* Not metadata now, whatever it was: never trusted as any without a check. */
void
hddirty(Hfs *fs, Buf *b)
{
	USED(fs);
	b->checked = 0;
	bdwrite(b);
}

static void
superwrite(Bdev *dev, Hsuper *sb, u64 no)
{
	Buf *b;

	b = bget(dev, no);
	hsuperpack(b->data, sb);
	hseal(b->data, no, Ksuper);
	b->checked = Ksuper;
	bdwrite(b);
}

void
hsuperpin(Hfs *fs)
{
	Buf *b;

	fs->sb.inotab = fs->inotab.d;
	b = bget(fs->dev, 1);
	hsuperpack(b->data, &fs->sb);
	hseal(b->data, 1, Ksuper);
	b->checked = Ksuper;
	fs->sbdirty = 0;
	hjpin(fs, b);
}

void
hsuperput(Hfs *fs)
{
	fs->sb.inotab = fs->inotab.d;
	superwrite(fs->dev, &fs->sb, 1);
}

void
htxbegin(Hfs *fs)
{
	fs->ntx++;
}

/*
 * The end of an operation that failed. The errors that come before any
 * change (no room: blocks are got before anything is changed; a bad
 * name; a file that exists...) leave the file system as it was. Any
 * other (a read or write that failed, a damaged block, no memory for
 * the cache) may have come part way through, so no more changes are
 * allowed until it's mounted again, as ext4 does when it can't finish
 * a transaction.
 */
static char *errclean[] = {
	Efull, Eexist, Enonexist, Enotempty, Ebadname, Etoolong, Eisdir, Enotdir,
	Erdonly, Ebroken, Efbig, Ebadarg,
};

void
htxerr(Hfs *fs)
{
	usize i;
	char *e;

	e = herrstr();
	for(i = 0; i < nelem(errclean); i++)
		if(strcmp(e, errclean[i]) == 0)
			break;
	if(i == nelem(errclean))
		fs->broken = 1;
	htxend(fs);
}

/*
 * The end of an operation that worked (or an inner one, whatever it
 * did): the transaction committed if it's large. The operation is done
 * whether or not the commit works; if it doesn't, the file system is
 * broken and says so, and refuses the next change.
 */
void
htxend(Hfs *fs)
{
	if(--fs->ntx > 0)
		return;
	if(fs->rdonly || fs->broken || fs->tx.n + fs->sbdirty < fs->txmax)
		return;
	if(waserror()){
		print("hearth: commit: %s\n", herrstr());
		return;
	}
	hcommit(fs);
	poperror();
}

/*
 * A new, empty file system on the first nblock blocks of dev: the
 * superblock, room for the journal, the inode table (16 slots: the
 * special files), the bitmaps, the name table holding the owner, an
 * empty root and lost and found, and the copy of the superblock in the
 * last block. Every special file is one extent.
 */
static void
put(Bdev *dev, u64 no, uchar *data, int kind)
{
	Buf *b;

	b = bget(dev, no);
	memmove(b->data, data, Hbsize);
	b->checked = 0;
	if(kind != Kinode && kind != Kdata){
		hseal(b->data, no, kind);
		b->checked = kind;
	}
	bdwrite(b);
}

static void
setbit(uchar *map, u64 i)
{
	map[i/8] |= 1 << (i%8);
}

static void
special(Hdinode *d, u64 ino, u32 mode, u64 start, u64 nblk, u64 now)
{
	Hext e;

	memset(d, 0, sizeof *d);
	d->ino = ino;
	d->mode = mode;
	d->flags = Fused;
	d->parent = Iroot;
	d->atime = d->mtime = d->ctime = d->btime = now;
	d->length = nblk*Hbsize;
	if(nblk == 0){
		d->flags |= Finline;
		d->length = 0;
		return;
	}
	e.start = start;
	e.len = nblk;
	hextpack(d->map, &e);
}

void
hformat(Bdev *dev, u64 nblock, char *name, uchar uuid[16])
{
	Hsuper sb;
	Hdinode d[Ifirst];
	uchar *blk;
	u64 j, at, itab, bmap, nbmap, imap, names, i, now;

	if(nblock > dev->nblock)
		nblock = dev->nblock;
	if(nblock < Hminblocks)
		error("hearth: too small for a file system");
	/* the bitmap is made one extent, so at most 65,535 blocks of it: about 8 TB */
	nbmap = (nblock + Hbitsper - 1) / Hbitsper;
	if(nbmap > Hextmax)
		error("hearth: too large for a file system");
	if(strlen(name) > 31)
		error(Etoolong);
	blk = malloc(Hbsize);
	if(blk == nil)
		error(Enomem);
	if(waserror()){
		free(blk);
		nexterror();
	}
	now = nsec();
	j = hjournallen(nblock);
	at = 2 + j;
	itab = at++;
	bmap = at;
	at += nbmap;
	imap = at++;
	names = at++;

	memset(&sb, 0, sizeof sb);
	sb.version = Hversion;
	sb.bsize = Hbsize;
	sb.nblock = nblock;
	memmove(sb.uuid, uuid, 16);
	memmove(sb.name, name, strlen(name));
	sb.jstart = 2;
	sb.jlen = j;
	sb.jreplay = 2;
	sb.jseq = 1;
	sb.nfree = nblock - at - 1;		/* the last block holds the copy */
	sb.ninode = Ifirst;
	sb.flags = Sclean;
	sb.made = sb.mounted = sb.checked = now;

	memset(d, 0, sizeof d);
	special(&sb.inotab, Iinotab, 0400, itab, 1, now);
	special(&d[Iroot], Iroot, DMDIR|0755, 0, 0, now);
	special(&d[Ibmap], Ibmap, 0400, bmap, nbmap, now);
	special(&d[Iimap], Iimap, 0400, imap, 1, now);
	special(&d[Inames], Inames, 0400, names, 1, now);
	special(&d[Ilost], Ilost, DMDIR|0700, 0, 0, now);

	memset(blk, 0, Hbsize);
	put(dev, 0, blk, Kdata);
	/* an old file system's journal mustn't be replayed into this one */
	for(i = 2; i < 2+j; i++)
		put(dev, i, blk, Kdata);
	for(i = 0; i < Ifirst; i++)
		hinodepack(blk + i*Hinosize, &d[i]);	/* a free slot is d[i] zero: number 0 */
	put(dev, itab, blk, Kinode);

	for(i = 0; i < nbmap; i++){
		u64 b, lo, hi;

		memset(blk, 0, Hbsize);
		lo = i*Hbitsper;
		hi = lo + Hbitsper;
		for(b = lo; b < hi && b < nblock; b++)
			if(b < at || b == nblock-1)
				setbit(blk, b-lo);
		put(dev, bmap+i, blk, Kbitmap);
	}

	memset(blk, 0, Hbsize);
	for(i = 0; i < Ifirst; i++)
		setbit(blk, i);
	put(dev, imap, blk, Kbitmap);

	memset(blk, 0, Hbsize);
	memmove(blk, "torch", 5);
	put(dev, names, blk, Knames);

	superwrite(dev, &sb, 1);
	superwrite(dev, &sb, nblock-1);
	bsync(dev);
	poperror();
	free(blk);
}

static void
freefs(Hfs *fs)
{
	hjclose(fs);
	free(fs->inotab.ext);
	free(fs->inotab.xblk);
	free(fs);
}

Hfs*
hmount(Bdev *dev, int rdonly)
{
	Hfs *fs;
	Buf *b;
	int ok;

	fs = malloc(sizeof *fs);
	if(fs == nil)
		error(Enomem);
	memset(fs, 0, sizeof *fs);
	fs->dev = dev;
	fs->rdonly = rdonly;
	if(waserror()){
		if(fs->namesf != nil)
			hiput(fs, fs->namesf);
		if(fs->imapf != nil)
			hiput(fs, fs->imapf);
		if(fs->bmapf != nil)
			hiput(fs, fs->bmapf);
		freefs(fs);
		nexterror();
	}
	if(dev->nblock < 2)
		error(Enotfs);
	b = bread(dev, 1);
	ok = hsealed(b->data, 1, Ksuper) && hsuperunpack(&fs->sb, b->data) == 0;
	brelse(b);
	if(!ok)
		error(Enotfs);
	if(fs->sb.nblock > dev->nblock || fs->sb.nblock < Hminblocks || fs->sb.jstart != 2 ||
	   fs->sb.jlen < Hjmin || fs->sb.jlen > Hjmax || fs->sb.jlen > fs->sb.nblock/2 ||
	   fs->sb.jreplay < fs->sb.jstart || fs->sb.jreplay >= fs->sb.jstart + fs->sb.jlen || fs->sb.jseq == 0)
		error(Enotfs);
	fs->dstart = 2 + fs->sb.jlen;
	fs->unclean = (fs->sb.flags & Sclean) == 0;
	hjopen(fs);		/* replays the journal: the superblock may be another now */
	fs->inotab.d = fs->sb.inotab;
	fs->inotab.ref = 1;
	fs->inotab.extdirty = -1;
	if((fs->inotab.d.flags & (Fused|Finline)) != Fused || fs->inotab.d.length % Hbsize != 0)
		hbad(fs, 1);
	hiextload(fs, &fs->inotab);
	if(fs->inotab.nblk*Hbsize != fs->inotab.d.length)
		hbad(fs, 1);
	fs->bgoal = fs->dstart;
	fs->bmapf = higet(fs, Ibmap);
	fs->imapf = higet(fs, Iimap);
	fs->namesf = higet(fs, Inames);
	hiextload(fs, fs->bmapf);
	hiextload(fs, fs->imapf);
	if(fs->bmapf->nblk*Hbitsper < fs->sb.nblock || fs->imapf->nblk*Hbitsper < fs->inotab.d.length/Hinosize)
		error(Enotfs);
	if(!rdonly){
		fs->sb.flags &= ~Sclean;
		fs->sb.mounted = nsec();
		superwrite(dev, &fs->sb, 1);
		bsync(dev);
	}
	poperror();
	return fs;
}

/*
 * Everything changed so far committed, and so on the disk (fsync). A
 * write that failed (now, or behind, since the last) leaves the disk
 * without a change the cache had: no more changes, and never marked
 * clean.
 */
void
hsync(Hfs *fs)
{
	if(fs->rdonly)
		return;
	hcommit(fs);
}

/* is an inode other than the special files in use? */
static int
inuse(Hfs *fs)
{
	Hinode *ip;

	for(ip = fs->inodes; ip != nil; ip = ip->link)
		if(ip != fs->bmapf && ip != fs->imapf && ip != fs->namesf)
			return 1;
	return 0;
}

/* commit, checkpoint, and write the superblock marked clean, and its copy */
static void
clean(Hfs *fs)
{
	hcommit(fs);
	hcheckpoint(fs);
	if(waserror()){
		fs->broken = 1;
		nexterror();
	}
	fs->sb.flags |= Sclean;
	hsuperput(fs);
	superwrite(fs->dev, &fs->sb, fs->sb.nblock-1);
	bsync(fs->dev);
	poperror();
}

/*
 * Only the special files may still be in use. A clean unmount commits,
 * checkpoints, and writes the superblock marked clean, and its copy. A
 * broken file system's running transaction is forgotten, never written:
 * the next mount replays what had committed.
 */
void
hunmount(Hfs *fs)
{
	if(inuse(fs))
		error(Einuse);
	if(!fs->rdonly && !fs->broken)
		clean(fs);
	if(fs->tx.n > 0)
		hjdiscard(fs);
	hiput(fs, fs->namesf);
	hiput(fs, fs->imapf);
	hiput(fs, fs->bmapf);
	freefs(fs);
}

/*
 * The machine is ending with the file system still mounted (a root is
 * in the namespaces of processes that outlive init): everything committed
 * and checkpointed, so the next mount has nothing to replay, and marked
 * clean unless a file removed while open is still open, its inode and
 * blocks never to be freed. It stays mounted, taking no more changes.
 */
void
hhalt(Hfs *fs)
{
	Hinode *ip;

	if(fs->rdonly || fs->broken)
		return;
	for(ip = fs->inodes; ip != nil; ip = ip->link)
		if(ip->removed)
			break;
	if(ip != nil){
		hcommit(fs);
		hcheckpoint(fs);
	}else
		clean(fs);
	fs->rdonly = 1;
}
