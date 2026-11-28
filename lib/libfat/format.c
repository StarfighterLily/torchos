/*
 * format.c: making a FAT file system (fat.h), for mkfat. The type and the
 * size of a cluster are chosen for the volume's size as fatgen103's
 * tables ("FAT Type Determination") have them, for 512-byte sectors.
 */
#include <u.h>
#include <libc.h>
#include "fat.h"

enum {
	Sec		= 512,
	Rsvd32		= 32,	/* FAT32's reserved sectors, at least */
	Rootent		= 512,
	Backup		= 6,	/* FAT32's copy of the boot sector, and of FSInfo after it */
	Zerosecs	= 16,	/* at least so many zeroed: what another file system is known by is in them */
};

/* up to so many sectors, so many sectors to a cluster; 0 ends a table */
typedef struct Row Row;
struct Row {
	u32	sectors;
	u32	clussec;
};

static Row tab16[] = {
	{32680, 2}, {262144, 4}, {524288, 8}, {1048576, 16}, {2097152, 32}, {4194304, 64}, {0, 0},
};
static Row tab32[] = {
	{532480, 1}, {16777216, 8}, {33554432, 16}, {67108864, 32}, {0xFFFFFFFF, 64}, {0, 0},
};

static int
bad(char *why)
{
	werrstr("%s", why);
	return -1;
}

/* where things are with this cluster size: the count of clusters, 0 if there's no room for any */
static u32
layout(Fat *f, u32 tot)
{
	u32 rootsecs, need;

	rootsecs = f->type == 32 ? 0 : Rootent*Fentsz/Sec;
	f->fatsec = f->type == 32 ? Rsvd32 : 1;
	f->fatlen = 1;
	for(;;){
		/* (a larger FAT leaves fewer clusters, so this ends) */
		if((u64)f->fatsec + (u64)f->nfat*f->fatlen + rootsecs + f->clussec > tot)
			return 0;
		f->nclus = (tot - f->fatsec - f->nfat*f->fatlen - rootsecs) / f->clussec;
		need = (((u64)f->nclus + 2)*f->type + 8*Sec-1) / (8*Sec);
		if(need <= f->fatlen)
			break;
		f->fatlen = need;
	}
	f->rootsec = f->fatsec + f->nfat*f->fatlen;
	f->datasec = f->rootsec + rootsecs;
	if(f->type == 32 && f->datasec % 8 != 0){
		/* clusters on 4 KB, which disks and flash would rather write */
		need = 8 - f->datasec % 8;
		f->fatsec += need;
		f->rootsec += need;
		f->datasec += need;
		if(f->datasec + f->clussec > tot)
			return 0;
		f->nclus = (tot - f->datasec) / f->clussec;
	}
	return f->nclus;
}

static int
fits(int type, u32 nclus)
{
	switch(type){
	case 12:
		return nclus >= 1 && nclus < 4085;
	case 16:
		return nclus >= 4085 && nclus < 65525;
	default:
		return nclus >= 65525 && nclus <= 0x0FFFFFF5;
	}
}

static int
choose(Fat *f, u32 tot, Ffmt *m)
{
	Row *r;

	f->type = m->type;
	if(f->type == 0)
		f->type = tot < 8400 ? 12 : tot < 1048576 ? 16 : 32;
	if(f->type != 12 && f->type != 16 && f->type != 32)
		return bad("a FAT file system is 12, 16 or 32");
	f->clussec = m->clussec;
	if(f->clussec != 0){
		if(f->clussec > 128 || (f->clussec & (f->clussec-1)) != 0)
			return bad("a cluster is 1 to 128 sectors, a power of two");
	}else if(f->type == 12){
		for(f->clussec = 1; f->clussec < 128 && layout(f, tot) >= 4085; f->clussec *= 2)
			;
	}else{
		for(r = f->type == 16 ? tab16 : tab32; r->sectors != 0 && tot > r->sectors; r++)
			;
		f->clussec = r->clussec != 0 ? r->clussec : 128;
		/* asked for a type the table has larger clusters for: smaller ones may do */
		while(f->clussec > 1 && layout(f, tot) < (f->type == 16 ? 4085U : 65525U))
			f->clussec /= 2;
	}
	if(layout(f, tot) == 0 || !fits(f->type, f->nclus))
		return bad("a FAT file system of that type and cluster can't be that size");
	return 0;
}

static int
zero(Fat *f, u32 sec, u32 n)
{
	u32 k;

	for(; n > 0; sec += k, n -= k){
		k = n < 128 ? n : 128;
		if(f->io(f, 1, f->zero, k*Sec, (vlong)sec*Sec) < 0)
			return -1;
	}
	return 0;
}

static int
put(Fat *f, uchar *s, u32 sec)
{
	return f->io(f, 1, s, Sec, (vlong)sec*Sec);
}

static void
padded(uchar *d, char *s, int n)
{
	for(; n > 0; n--, d++)
		*d = *s != 0 ? *s++ : ' ';
}

static int
writevol(Fat *f, u32 tot, Ffmt *m)
{
	uchar b[Sec], *x;
	char *label;
	u32 i, t, z;

	label = m->label[0] != 0 ? m->label : "NO NAME";
	z = f->datasec > Zerosecs ? f->datasec : Zerosecs;
	if(z > tot)
		z = tot;
	if(zero(f, 0, z) < 0)
		return -1;
	if(f->type == 32 && zero(f, f->datasec, f->clussec) < 0)
		return -1;

	/* the FATs: the media byte, a clean end of chain, FAT32's root */
	memset(b, 0, Sec);
	switch(f->type){
	case 12:
		b[0] = 0xF8;
		b[1] = b[2] = 0xFF;
		break;
	case 16:
		PUT16(b, 0xFFF8);
		PUT16(b+2, 0xFFFF);
		break;
	default:
		PUT32(b, 0x0FFFFFF8);
		PUT32(b+4, 0x0FFFFFFF);
		PUT32(b+8, 0x0FFFFFFF);
		break;
	}
	for(i = 0; i < f->nfat; i++)
		if(put(f, b, f->fatsec + i*f->fatlen) < 0)
			return -1;

	/* the root's first entry is the label */
	if(m->label[0] != 0){
		memset(b, 0, Sec);
		padded(b, label, 11);
		b[11] = Avolume;
		t = f->now();
		fatputtime(b+24, b+22, t);
		if(put(f, b, f->type == 32 ? f->datasec : f->rootsec) < 0)
			return -1;
	}

	m->nfree = f->nclus;
	if(f->type == 32){
		m->nfree--;
		memset(b, 0, Sec);
		PUT32(b, 0x41615252);
		PUT32(b+484, 0x61417272);
		PUT32(b+488, m->nfree);
		PUT32(b+492, 3U);
		PUT32(b+508, 0xAA550000);
		if(put(f, b, 1) < 0 || put(f, b, Backup+1) < 0)
			return -1;
	}

	/* the boot sector last, so a volume half made isn't one */
	memset(b, 0, Sec);
	x = f->type == 32 ? b+64 : b+36;	/* what's the same in both, in different places */
	b[0] = 0xEB;
	b[1] = x+26 - (b+2);
	b[2] = 0x90;
	padded(b+3, "TORCH", 8);
	PUT16(b+11, Sec);
	b[13] = f->clussec;
	PUT16(b+14, f->fatsec);
	b[16] = f->nfat;
	if(f->type != 32)
		PUT16(b+17, Rootent);
	if(f->type != 32 && tot < 0x10000)
		PUT16(b+19, tot);
	else
		PUT32(b+32, tot);
	b[21] = 0xF8;
	PUT16(b+24, 63);	/* sectors and heads, for what still asks */
	PUT16(b+26, 255);
	PUT32(b+28, m->hidden);
	if(f->type == 32){
		PUT32(b+36, f->fatlen);
		PUT32(b+44, 2U);
		PUT16(b+48, 1);
		PUT16(b+50, Backup);
	}else
		PUT16(b+22, f->fatlen);
	x[0] = 0x80;
	x[2] = 0x29;
	PUT32(x+3, m->serial);
	padded(x+7, label, 11);
	padded(x+18, f->type == 12 ? "FAT12" : f->type == 16 ? "FAT16" : "FAT32", 8);
	x[26] = 0xF4;		/* booted from: hlt, again */
	x[27] = 0xEB;
	x[28] = 0xFD;
	b[510] = 0x55;
	b[511] = 0xAA;
	if(f->type == 32 && put(f, b, Backup) < 0)
		return -1;
	return put(f, b, 0);
}

int
fatformat(Fat *f, vlong size, Ffmt *m)
{
	u32 tot;
	char *p;
	int r;

	for(p = m->label; *p != 0; p++)
		if(*p < 0x20 || *p >= 0x7F || (*p >= 'a' && *p <= 'z') || strchr("\"*+,./:;<=>?[\\]|", *p) != nil)
			return bad("a label is up to 11 capitals, digits and spaces");
	tot = size/Sec > 0xFFFFFFFFLL ? 0xFFFFFFFF : size/Sec;
	f->secsize = Sec;
	f->nfat = 2;
	if(choose(f, tot, m) < 0)
		return -1;
	m->type = f->type;
	m->clussec = f->clussec;
	if((f->zero = mallocz(128*Sec, 1)) == nil)
		return bad("out of memory");
	r = writevol(f, tot, m);
	free(f->zero);
	f->zero = nil;
	return r;
}
