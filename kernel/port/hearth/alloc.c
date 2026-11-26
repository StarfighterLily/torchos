/*
 * alloc.c: the block and inode bitmaps (docs/storage.md, "Special
 * files"). Each is a file of bitmap blocks, Hbitsper bits a block; a bit
 * past the end of what it maps is 0 and never looked at.
 */
#include "hearthsys.h"
#include "hearth.h"

static int
bit(uchar *map, u32 i)
{
	return (map[i/8] >> (i%8)) & 1;
}

/*
 * The first clear bit in [lo, hi) of a bitmap block, or hi; and in
 * *run how many clear ones follow it, up to want.
 */
static u32
clearrun(uchar *map, u32 lo, u32 hi, u32 want, u32 *run)
{
	u32 i, n;

	for(i = lo; i < hi; i++){
		if(i%8 == 0 && i+8 <= hi && map[i/8] == 0xFF){
			i += 7;
			continue;
		}
		if(!bit(map, i))
			break;
	}
	n = 0;
	while(i+n < hi && n < want && !bit(map, i+n))
		n++;
	*run = n;
	return i;
}

/* Set (or clear) n bits from bit; error if one already was (wasn't). */
static void
mark(Hfs *fs, Hinode *f, u64 first, u64 n, int set)
{
	Buf *b;
	u32 j, lo, hi;

	while(n > 0){
		b = hmread(fs, hbmap(fs, f, first / Hbitsper), Kbitmap);
		lo = first % Hbitsper;
		hi = lo + n < Hbitsper ? lo + n : Hbitsper;
		for(j = lo; j < hi; j++)
			if(bit(b->data, j) == set){
				brelse(b);
				fs->broken = 1;
				errorf("hearth: %s %llu %s twice", f == fs->bmapf ? "block" : "inode",
					first + (j - lo), set ? "allocated" : "freed");
			}
		for(j = lo; j < hi; j++)
			b->data[j/8] ^= 1 << (j%8);
		hmdirty(fs, b, Kbitmap);
		first += hi - lo;
		n -= hi - lo;
	}
}

/* The first clear run in bits [lo, hi) of f, or hi. */
static u64
search(Hfs *fs, Hinode *f, u64 lo, u64 hi, u32 want, u32 *got)
{
	Buf *b;
	u64 fb, base;
	u32 i, end;

	while(lo < hi){
		fb = lo / Hbitsper;
		base = fb * Hbitsper;
		end = Hbitsper;
		if(hi - base < end)
			end = hi - base;
		b = hmread(fs, hbmap(fs, f, fb), Kbitmap);
		i = clearrun(b->data, lo - base, end, want, got);
		brelse(b);
		if(i < end)
			return base + i;
		lo = base + end;
	}
	return hi;
}

/* The first free run in [lo, hi) the journal lets be had, or hi. */
static u64
usable(Hfs *fs, u64 lo, u64 hi, u32 want, u32 *got)
{
	u64 b, skip;
	u32 n;

	while(lo < hi){
		b = search(fs, fs->bmapf, lo, hi, want, got);
		if(b == hi)
			return hi;
		n = hjavail(fs, b, *got, &skip);
		if(n > 0){
			*got = n;
			return b;
		}
		lo = skip;
	}
	return hi;
}

/*
 * Up to want free blocks in a row, from goal on if it can, else the
 * first free ones after the journal: the first, and in *got how many.
 * Blocks freed but not yet to be had again (journal.c) are passed over.
 */
u64
hballoc(Hfs *fs, u64 goal, u32 want, u32 *got)
{
	u64 b, avail;

	hwritable(fs);
	if(want == 0)
		want = 1;
	avail = fs->sb.nfree - fs->nexcl;
	if(avail == 0)
		error(Efull);
	if(goal < fs->dstart || goal >= fs->sb.nblock)
		goal = fs->bgoal;
	b = usable(fs, goal, fs->sb.nblock, want, got);
	if(b == fs->sb.nblock){
		b = usable(fs, fs->dstart, goal, want, got);
		if(b == goal){
			fs->broken = 1;
			errorf("hearth: %llu blocks free but none in the bitmap", avail);
		}
	}
	if(*got > avail)
		*got = avail;
	mark(fs, fs->bmapf, b, *got, 1);
	fs->sb.nfree -= *got;
	fs->sbdirty = 1;
	fs->bgoal = b + *got;
	return b;
}

void
hbfree(Hfs *fs, u64 no, u32 n)
{
	if(no < fs->dstart || no + n > fs->sb.nblock - 1 || no + n < no){
		fs->broken = 1;
		hbad(fs, no);
	}
	hjfreed(fs, no, n);
	mark(fs, fs->bmapf, no, n, 0);
	fs->sb.nfree += n;
	fs->sbdirty = 1;
}

/*
 * A free inode slot, the table grown by a block of free slots (and the
 * inode bitmap by a block, when it maps no more) if there is none.
 */
u64
hialloc(Hfs *fs)
{
	Buf *b;
	Hdinode d;
	u64 nslot, ino, blk;
	u32 got, i;

	hwritable(fs);
	nslot = fs->inotab.d.length / Hinosize;
	ino = search(fs, fs->imapf, Ifirst, nslot, 1, &got);
	if(ino == nslot){
		if(nslot + Hinoperblk > fs->imapf->nblk * Hbitsper){
			blk = hgrow(fs, fs->imapf, 1, 0);
			b = hmget(fs, blk);
			hmdirty(fs, b, Kbitmap);
			fs->imapf->d.length += Hbsize;
			hiupdate(fs, fs->imapf);
		}
		blk = hgrow(fs, &fs->inotab, 1, 0);
		b = hmget(fs, blk);
		memset(&d, 0, sizeof d);
		for(i = 0; i < Hinoperblk; i++)
			hinodepack(b->data + i*Hinosize, &d);
		hmdirty(fs, b, Kinode);
		fs->inotab.d.length += Hbsize;
		hiupdate(fs, &fs->inotab);
	}
	mark(fs, fs->imapf, ino, 1, 1);
	fs->sb.ninode++;
	fs->sbdirty = 1;
	return ino;
}

void
hifree(Hfs *fs, u64 ino)
{
	if(ino < Ifirst || ino >= fs->inotab.d.length / Hinosize){
		fs->broken = 1;
		errorf("hearth: freeing inode %llu", ino);
	}
	mark(fs, fs->imapf, ino, 1, 0);
	fs->sb.ninode--;
	fs->sbdirty = 1;
}

/* Is the bit set: for the tests and the checker. */
int
hbmapget(Hfs *fs, int which, u64 i)
{
	Hinode *f;
	Buf *b;
	int v;

	f = which == Ibmap ? fs->bmapf : fs->imapf;
	b = hmread(fs, hbmap(fs, f, i / Hbitsper), Kbitmap);
	v = bit(b->data, i % Hbitsper);
	brelse(b);
	return v;
}
