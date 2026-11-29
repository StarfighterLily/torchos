/*
 * fmt.c: Hearth's on-disk format (docs/storage.md, "Byte by byte"):
 * CRC32C, little-endian integers, metadata trailers, and packing the
 * superblock, inodes, extents and directory records.
 */
#include "hearthsys.h"
#include "hearth.h"

/*
 * CRC32C (Castagnoli, reflected polynomial 0x82F63B78, as iSCSI and ext4),
 * a nibble at a time from a table small enough to be constant. Like
 * zlib's crc32, crc is what the last call gave, 0 to begin; the CRC of
 * "123456789" is 0xE3069283.
 */
static const u32 crctab[16] = {
	0x00000000, 0x105ec76f, 0x20bd8ede, 0x30e349b1, 0x417b1dbc, 0x5125dad3, 0x61c69362, 0x7198540d,
	0x82f63b78, 0x92a8fc17, 0xa24bb5a6, 0xb21572c9, 0xc38d26c4, 0xd3d3e1ab, 0xe330a81a, 0xf36e6f75,
};

u32
crc32c(u32 crc, void *v, usize n)
{
	uchar *p;

	p = v;
	crc = ~crc;
	while(n-- > 0){
		crc ^= *p++;
		crc = (crc >> 4) ^ crctab[crc & 15];
		crc = (crc >> 4) ^ crctab[crc & 15];
	}
	return ~crc;
}

u16
hg16(uchar *p)
{
	return p[0] | p[1]<<8;
}

u32
hg32(uchar *p)
{
	return p[0] | p[1]<<8 | p[2]<<16 | (u32)p[3]<<24;
}

u64
hg64(uchar *p)
{
	return hg32(p) | (u64)hg32(p+4)<<32;
}

void
hp16(uchar *p, u16 v)
{
	p[0] = v;
	p[1] = v>>8;
}

void
hp32(uchar *p, u32 v)
{
	p[0] = v;
	p[1] = v>>8;
	p[2] = v>>16;
	p[3] = v>>24;
}

void
hp64(uchar *p, u64 v)
{
	hp32(p, v);
	hp32(p+4, v>>32);
}

/* The trailer: the block's number, its kind, and a CRC of all before. */
void
hseal(uchar *b, u64 no, int kind)
{
	hp64(b+Hcontents, no);
	hp32(b+Hcontents+8, kind);
	hp32(b+Hbsize-4, crc32c(0, b, Hbsize-4));
}

int
hsealed(uchar *b, u64 no, int kind)
{
	return hg64(b+Hcontents) == no && hg32(b+Hcontents+8) == (u32)kind &&
		hg32(b+Hbsize-4) == crc32c(0, b, Hbsize-4);
}

static char magic[8] = "HEARTH1";

int
hsuperis(uchar *b, uchar uuid[16])
{
	if(memcmp(b, magic, 8) != 0)
		return 0;
	memmove(uuid, b+24, 16);
	return 1;
}

/* The contents only: the caller seals it with the number it goes to. */
void
hsuperpack(uchar *b, Hsuper *s)
{
	memset(b, 0, Hbsize);
	memmove(b, magic, 8);
	hp32(b+8, s->version);
	hp32(b+12, s->bsize);
	hp64(b+16, s->nblock);
	memmove(b+24, s->uuid, 16);
	memmove(b+40, s->name, 32);
	hp64(b+72, s->jstart);
	hp64(b+80, s->jlen);
	hp64(b+88, s->jreplay);
	hp64(b+96, s->jseq);
	hp64(b+104, s->nfree);
	hp64(b+112, s->ninode);
	hp32(b+120, s->flags);
	hp64(b+128, s->made);
	hp64(b+136, s->mounted);
	hp64(b+144, s->checked);
	hp64(b+152, s->orphan);
	hinodepack(b+256, &s->inotab);
}

int
hsuperunpack(Hsuper *s, uchar *b)
{
	if(memcmp(b, magic, 8) != 0)
		return -1;
	memset(s, 0, sizeof *s);
	s->version = hg32(b+8);
	s->bsize = hg32(b+12);
	s->nblock = hg64(b+16);
	memmove(s->uuid, b+24, 16);
	memmove(s->name, b+40, 32);
	s->name[31] = 0;
	s->jstart = hg64(b+72);
	s->jlen = hg64(b+80);
	s->jreplay = hg64(b+88);
	s->jseq = hg64(b+96);
	s->nfree = hg64(b+104);
	s->ninode = hg64(b+112);
	s->flags = hg32(b+120);
	s->made = hg64(b+128);
	s->mounted = hg64(b+136);
	s->checked = hg64(b+144);
	s->orphan = hg64(b+152);
	if(s->version != Hversion || s->bsize != Hbsize)
		return -1;
	return hinodeunpack(&s->inotab, b+256, Iinotab);
}

void
hinodepack(uchar *p, Hdinode *d)
{
	memset(p, 0, Hinosize);
	hp64(p, d->ino);
	hp32(p+8, d->mode);
	hp32(p+12, d->flags);
	hp32(p+16, d->vers);
	hp32(p+20, d->uid);
	hp32(p+24, d->muid);
	hp32(p+28, d->gen);
	hp64(p+32, d->length);
	hp64(p+40, d->parent);
	hp64(p+48, d->atime);
	hp64(p+56, d->mtime);
	hp64(p+64, d->ctime);
	hp64(p+72, d->btime);
	hp64(p+80, d->extblk);
	memmove(p+88, d->map, Hinline);
	hp32(p+248, d->onext);
	hp32(p+252, crc32c(0, p, 252));
}

/*
 * A free slot is all zeros but its generation, and has a right CRC too.
 * Its number is 0, so it's unpacked as inode ino with no flags.
 */
int
hinodeunpack(Hdinode *d, uchar *p, u64 ino)
{
	if(hg32(p+252) != crc32c(0, p, 252))
		return -1;
	memset(d, 0, sizeof *d);
	d->ino = hg64(p);
	d->mode = hg32(p+8);
	d->flags = hg32(p+12);
	d->vers = hg32(p+16);
	d->uid = hg32(p+20);
	d->muid = hg32(p+24);
	d->gen = hg32(p+28);
	d->length = hg64(p+32);
	d->parent = hg64(p+40);
	d->atime = hg64(p+48);
	d->mtime = hg64(p+56);
	d->ctime = hg64(p+64);
	d->btime = hg64(p+72);
	d->extblk = hg64(p+80);
	memmove(d->map, p+88, Hinline);
	d->onext = hg32(p+248);
	if(d->ino == 0 && (d->flags & Fused) == 0){
		d->ino = ino;
		return 0;
	}
	if(d->ino != ino)
		return -1;
	return 0;
}

/*
 * An inode in use that the code can trust: only the flags and mode bits
 * there are, inline data that fits and nothing past its length, and a
 * directory of blocks a whole number of them. 0, or -1.
 */
int
hinodevalid(Hdinode *d)
{
	u64 i;

	if((d->flags & ~(Fused|Finline|Forphan)) != 0 || (d->onext != 0 && (d->flags & Forphan) == 0))
		return -1;
	if((d->mode & ~(DMDIR|DMAPPEND|DMEXCL|0777)) != 0)
		return -1;
	if(d->flags & Finline){
		if(d->length > Hinline || d->extblk != 0)
			return -1;
		for(i = d->length; i < Hinline; i++)
			if(d->map[i] != 0)
				return -1;
		return 0;
	}
	if((d->mode & DMDIR) && d->length % Hbsize != 0)
		return -1;
	return 0;
}

void
hextunpack(Hext *e, uchar *p)
{
	u64 v;

	v = hg64(p);
	e->start = v & 0xFFFFFFFFFFFFULL;
	e->len = v >> 48;
}

void
hextpack(uchar *p, Hext *e)
{
	hp64(p, (e->start & 0xFFFFFFFFFFFFULL) | (u64)e->len<<48);
}

/* A record's size for a name of namelen bytes: 4-byte aligned. */
int
hrecsize(int namelen)
{
	return (Hdirhdr + namelen + 3) & ~3;
}

/*
 * The directory record at p, with avail bytes from p to the end of its
 * block (or inline area). The entry's name is NUL-terminated in e.
 */
int
hdirrec(uchar *p, int avail, Hdirent *e, int *reclen)
{
	int rl, nl;

	if(avail < Hdirhdr)
		return -1;
	rl = hg16(p+8);
	nl = p[10];
	if(rl < Hdirhdr || (rl & 3) != 0 || rl > avail)
		return -1;
	e->ino = hg64(p);
	e->type = p[11];
	e->namelen = nl;
	if(e->ino != 0 && (nl == 0 || hrecsize(nl) > rl))
		return -1;
	if(e->ino == 0)
		nl = 0;
	memmove(e->name, p+Hdirhdr, nl);
	e->name[nl] = 0;
	*reclen = rl;
	return 0;
}

/* A sixteenth of the blocks, within limits (docs/storage.md, "Tools"). */
u64
hjournallen(u64 nblock)
{
	u64 j;

	j = nblock/16;
	if(j < Hjmin)
		j = Hjmin;
	if(j > Hjmax)
		j = Hjmax;
	return j;
}
