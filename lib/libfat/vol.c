/*
 * vol.c: a FAT volume (fat.h): its boot sector, the cache of the FAT's
 * and directories' sectors, the FAT, files' data, and the order things
 * reach the disk in (docs/storage.md, "FAT").
 *
 * The cache holds only the FAT and directories: data goes straight through. A dirty
 * directory sector in it may always be written after the dirty FAT
 * sectors; what must go the other way round (a removed file's entry
 * before its clusters) is written by its own call as it happens. The
 * FAT's sectors go in no order among themselves, so a chain the disk
 * has is joined to what's added to it only when that's there (fatlink).
 */
#include <u.h>
#include <libc.h>
#include "fat.h"

int
fatcorrupt(Fat *f, char *why)
{
	f->bad = 1;
	werrstr("file system damaged: %s", why);
	return -1;
}

/* a change is to be made: may it? The clean bit is off on the disk before it is */
static int	setclean(Fat*, int);
static int	put(Fat*, void*, long, vlong);

int
fatbegin(Fat *f)
{
	if(f->rdonly){
		werrstr("file system read-only");
		return -1;
	}
	if(f->bad){
		werrstr("file system damaged: no changes");
		return -1;
	}
	if(!f->marked){
		if(setclean(f, 0) < 0)
			return -1;
		f->marked = 1;
	}
	return 0;
}

/* the cache */

static int
wrblk(Fat *f, Fblk *b)
{
	u32 i, rel;

	if(!b->isfat || !f->mirror)
		return put(f, b->data, f->secsize, (vlong)b->sec * f->secsize);
	rel = b->sec - (f->fatsec + f->curfat*f->fatlen);
	for(i = 0; i < f->nfat; i++)
		if(put(f, b->data, f->secsize, (vlong)(f->fatsec + i*f->fatlen + rel) * f->secsize) < 0)
			return -1;
	return 0;
}

static int
put(Fat *f, void *buf, long n, vlong off)
{
	f->unflushed = 1;
	return f->io(f, 1, buf, n, off);
}

/*
 * Out of the disk's own write cache, before anything written after: the
 * order of writes a disk keeps is only that of those on either side of
 * a flush.
 */
static int
barrier(Fat *f)
{
	if(!f->unflushed)
		return 0;
	if(f->flush != nil && f->flush(f) < 0){
		f->bad = 1;
		return -1;
	}
	f->unflushed = 0;
	return 0;
}

int
fatwriteblks(Fat *f, int isfat)
{
	Fblk *b;
	int i, j, any;

	any = 0;
	for(i = 0; i < Fnset; i++)
		for(j = 0; j < Fnway; j++){
			b = &f->blk[i][j];
			if(!b->valid || !b->dirty || b->isfat != isfat)
				continue;
			/* a directory's: after the data its entries say is there, with or without a change to the FAT */
			if(!any && !isfat && barrier(f) < 0)
				return -1;
			b->dirty = 0;
			any = 1;
			if(wrblk(f, b) < 0){
				f->bad = 1;
				return -1;
			}
		}
	return any ? barrier(f) : 0;
}

Fblk*
fatblk(Fat *f, u32 sec, int isfat)
{
	Fblk *b, *set;
	int j;

	set = f->blk[sec % Fnset];
	for(j = 0; j < Fnway; j++){
		b = &set[j];
		if(b->valid && b->sec == sec){
			b->used = ++f->clock;
			return b;
		}
	}
	b = &set[0];
	for(j = 0; j < Fnway; j++){
		if(!set[j].valid){
			b = &set[j];
			break;
		}
		if(set[j].used < b->used)
			b = &set[j];
	}
	if(b->valid && b->dirty && (fatwriteblks(f, 1) < 0 || fatwriteblks(f, 0) < 0))
		return nil;
	if(b->data == nil && (b->data = malloc(f->secsize)) == nil){
		werrstr("out of memory");
		return nil;
	}
	b->valid = 0;
	if(f->io(f, 0, b->data, f->secsize, (vlong)sec * f->secsize) < 0)
		return nil;
	b->valid = 1;
	b->dirty = 0;
	b->isfat = isfat;
	b->sec = sec;
	b->used = ++f->clock;
	return b;
}

/* a cluster's sectors are something else now */
static void
drop(Fat *f, u32 clus)
{
	u32 sec;
	int i, j;

	sec = fatclussec(f, clus);
	for(i = 0; i < Fnset; i++)
		for(j = 0; j < Fnway; j++)
			if(f->blk[i][j].valid && f->blk[i][j].sec - sec < f->clussec)
				f->blk[i][j].valid = 0;
}

/* the FAT */

u32
fatclussec(Fat *f, u32 clus)
{
	return f->datasec + (clus-2)*f->clussec;
}

static int
isclus(Fat *f, u32 c)
{
	return c >= 2 && c - 2 < f->nclus;
}

/* the FAT's byte at off: its sector in the cache */
static uchar*
fatbyte(Fat *f, u32 off, Fblk **bp)
{
	Fblk *b;

	if((b = fatblk(f, f->fatsec + f->curfat*f->fatlen + off/f->secsize, 1)) == nil)
		return nil;
	if(bp != nil)
		*bp = b;
	return b->data + off%f->secsize;
}

/* what the FAT says of c, which is a cluster: the next, or Cfree, Cbad, Ceoc */
static int
getent(Fat *f, u32 c, u32 *v)
{
	uchar *p;
	u32 x, off;

	switch(f->type){
	case 12:
		off = c + c/2;		/* an entry may be in two sectors */
		if((p = fatbyte(f, off, nil)) == nil)
			return -1;
		x = *p;
		if((p = fatbyte(f, off+1, nil)) == nil)
			return -1;
		x |= (u32)*p << 8;
		x = c&1 ? x>>4 : x & 0xFFF;
		if(x >= 0xFF7)
			x = x == 0xFF7 ? Cbad : Ceoc;
		break;
	case 16:
		if((p = fatbyte(f, c*2, nil)) == nil)
			return -1;
		x = GET16(p);
		if(x >= 0xFFF7)
			x = x == 0xFFF7 ? Cbad : Ceoc;
		break;
	default:
		if((p = fatbyte(f, c*4, nil)) == nil)
			return -1;
		x = GET32(p) & 0x0FFFFFFF;
		if(x >= 0x0FFFFFF7)
			x = x == 0x0FFFFFF7 ? Cbad : Ceoc;
		break;
	}
	if(x != Cfree && x != Cbad && x != Ceoc && !isclus(f, x))
		return fatcorrupt(f, "a chain out of the volume");
	*v = x;
	return 0;
}

static int
setent(Fat *f, u32 c, u32 v)
{
	Fblk *b;
	uchar *p;
	u32 off;

	switch(f->type){
	case 12:
		off = c + c/2;
		v &= 0xFFF;
		if((p = fatbyte(f, off, &b)) == nil)
			return -1;
		*p = c&1 ? (*p & 0x0F) | v<<4 : v;
		b->dirty = 1;
		if((p = fatbyte(f, off+1, &b)) == nil)
			return -1;
		*p = c&1 ? v>>4 : (*p & 0xF0) | v>>8;
		b->dirty = 1;
		break;
	case 16:
		if((p = fatbyte(f, c*2, &b)) == nil)
			return -1;
		PUT16(p, v);
		b->dirty = 1;
		break;
	default:
		if((p = fatbyte(f, c*4, &b)) == nil)
			return -1;
		v = (v & 0x0FFFFFFF) | (GET32(p) & 0xF0000000);		/* the top four bits are kept */
		PUT32(p, v);
		b->dirty = 1;
		break;
	}
	return 0;
}

/* the clean bit, in the FAT's second entry: 1 if clean, or there's none (FAT12) */
static int
getclean(Fat *f)
{
	uchar *p;

	if(f->type == 12)
		return 1;
	if((p = fatbyte(f, f->type == 16 ? 3 : 7, nil)) == nil)
		return -1;
	return (*p & (f->type == 16 ? 0x80 : 0x08)) != 0;
}

/* written at once; a write that fails (a disk not writable) leaves it as it was, and the volume good */
static int
setclean(Fat *f, int on)
{
	Fblk *b;
	uchar *p, bit;
	int dirty;

	if(f->type == 12 || f->wasdirty)
		return 0;
	if((p = fatbyte(f, f->type == 16 ? 3 : 7, &b)) == nil)
		return -1;
	bit = f->type == 16 ? 0x80 : 0x08;
	dirty = b->dirty;
	if(on)
		*p |= bit;
	else
		*p &= ~bit;
	b->dirty = 0;
	if(wrblk(f, b) < 0){
		*p ^= bit;
		b->dirty = dirty;
		return -1;
	}
	return on ? 0 : barrier(f);
}

u32
fatalloc(Fat *f, u32 after)
{
	u32 c, i, v;

	c = after != 0 ? after+1 : f->hint;
	for(i = 0; i < f->nclus; i++, c++){
		if(!isclus(f, c))
			c = 2;
		if(getent(f, c, &v) < 0)
			return 0;
		if(v == Cfree){
			if(setent(f, c, Ceoc) < 0){
				f->bad = 1;
				return 0;
			}
			if(f->nfree != ~0U && f->nfree > 0)
				f->nfree--;
			f->hint = c+1;
			f->infochanged = 1;
			return c;
		}
	}
	if(f->nfree != 0)
		f->infochanged = 1;
	f->nfree = 0;
	werrstr("file system full");
	return 0;
}

int
fatfreechain(Fat *f, u32 c, int isdir)
{
	u32 i, v;

	for(i = 0; ; i++){
		if(!isclus(f, c) || i >= f->nclus)
			return fatcorrupt(f, "a chain out of the volume");
		if(getent(f, c, &v) < 0)
			return -1;
		if(v == Cfree || v == Cbad)
			return fatcorrupt(f, "a chain with a free cluster");
		if(setent(f, c, Cfree) < 0){
			f->bad = 1;
			return -1;
		}
		if(f->nfree != ~0U && ++f->nfree > f->nclus)
			f->nfree = ~0U;		/* it was wrong */
		f->infochanged = 1;
		if(isdir)
			drop(f, c);
		if(v == Ceoc)
			return 0;
		c = v;
	}
}

int
fatclus(Fat *f, Fnode *n, u32 i, u32 *clus)
{
	u32 v;

	if(n->clus == 0)
		return 0;
	if(n->cc == 0 || n->ci > i){
		if(!isclus(f, n->clus))
			return fatcorrupt(f, "a file's first cluster");
		n->ci = 0;
		n->cc = n->clus;
	}
	while(n->ci < i){
		if(n->to != 0 && n->cc == n->from)
			v = n->to;
		else if(getent(f, n->cc, &v) < 0)
			return -1;
		if(v == Ceoc)
			return 0;
		if(v == Cfree || v == Cbad || n->ci+1 >= f->nclus)
			return fatcorrupt(f, "a chain with a free cluster, or no end");
		n->cc = v;
		n->ci++;
	}
	*clus = n->cc;
	return 1;
}

int
fatzeroclus(Fat *f, u32 clus)
{
	drop(f, clus);
	if(put(f, f->zero, f->cluslen, (vlong)fatclussec(f, clus) * f->secsize) < 0){
		f->bad = 1;
		return -1;
	}
	return 0;
}

/* n's clusters made need, the new ones' data whatever was there: all of them, or none and -1 */
static int
growto(Fat *f, Fnode *n, u32 need)
{
	u32 c, oldci, oldcc, first;
	int r;

	first = 0;
	oldci = oldcc = 0;
	if(n->clus == 0){
		if(n->size != 0)
			return fatcorrupt(f, "a file longer than its chain");
		if((c = fatalloc(f, 0)) == 0)
			return -1;
		n->clus = n->cc = first = c;
		n->ci = 0;
	}
	if((r = fatclus(f, n, need-1, &c)) != 0)
		return r < 0 ? -1 : 0;
	if(first == 0){
		oldci = n->ci;
		oldcc = n->cc;
	}
	while(n->ci < need-1){
		if((c = fatalloc(f, n->cc)) == 0)
			goto undo;
		if(first == 0)
			first = c;
		if(oldcc != 0 && n->cc == oldcc && n->to == 0){
			n->from = oldcc;
			n->to = c;
		}else if(setent(f, n->cc, c) < 0){
			f->bad = 1;
			goto undo;
		}
		n->cc = c;
		n->ci++;
	}
	return 0;
undo:
	if(!f->bad && first != 0){
		if(n->to == first)
			n->to = 0;
		else if(oldcc != 0 && setent(f, oldcc, Ceoc) < 0)
			f->bad = 1;
		if(fatfreechain(f, first, n->isdir) < 0)
			f->bad = 1;
	}
	if(oldcc == 0)
		n->clus = 0;
	n->ci = oldci;
	n->cc = oldcc;
	return -1;
}

int
fatgrowdir(Fat *f, Fnode *d)
{
	u32 c, i;
	int r;

	i = d->cc != 0 ? d->ci : 0;
	while((r = fatclus(f, d, i, &c)) == 1)
		i++;
	if(r < 0)
		return -1;
	if((c = fatalloc(f, d->cc)) == 0)
		return -1;
	if(fatzeroclus(f, c) < 0 || fatwriteblks(f, 1) < 0 || setent(f, d->cc, c) < 0){
		f->bad = 1;
		return -1;
	}
	return 0;
}

/* data */

/* cnt bytes of n at off, which its clusters hold; contiguous ones in one transfer */
static int
rw(Fat *f, Fnode *n, int write, uchar *buf, long cnt, u32 off)
{
	u32 c, c1, i, o;
	long k;
	int r;

	while(cnt > 0){
		i = off / f->cluslen;
		o = off % f->cluslen;
		if((r = fatclus(f, n, i, &c)) < 0)
			return -1;
		if(r == 0)
			return fatcorrupt(f, "a file longer than its chain");
		k = f->cluslen - o;
		while(k < cnt){
			if((r = fatclus(f, n, ++i, &c1)) < 0)
				return -1;
			if(r == 0 || c1 != c + (o + k)/f->cluslen)
				break;
			k += f->cluslen;
		}
		if(k > cnt)
			k = cnt;
		if((write ? put(f, buf, k, (vlong)fatclussec(f, c) * f->secsize + o) :
		   f->io(f, 0, buf, k, (vlong)fatclussec(f, c) * f->secsize + o)) < 0){
			if(write)
				f->bad = 1;
			return -1;
		}
		buf += k;
		off += k;
		cnt -= k;
	}
	return 0;
}

long
fatread(Fat *f, Fnode *n, void *buf, long cnt, vlong off)
{
	if(n->isdir){
		werrstr("file is a directory");
		return -1;
	}
	if(off < 0 || cnt < 0){
		werrstr("bad offset");
		return -1;
	}
	if(off >= n->size)
		return 0;
	if(cnt > n->size - off)
		cnt = n->size - off;
	if(rw(f, n, 0, buf, cnt, off) < 0)
		return -1;
	return cnt;
}

/* n's bytes from its end to end are clusters of its own now, and zeros up to zeroto; its size is the caller's to set */
static int
extend(Fat *f, Fnode *n, u32 zeroto, u32 end)
{
	u32 o, k;

	if(growto(f, n, (end-1)/f->cluslen + 1) < 0)
		return -1;
	for(o = n->size; o < zeroto; o += k){
		k = f->cluslen - o%f->cluslen;
		if(k > zeroto - o)
			k = zeroto - o;
		if(rw(f, n, 1, f->zero, k, o) < 0)
			return -1;
	}
	return 0;
}

/* n's contents have changed */
static int
touched(Fat *f, Fnode *n)
{
	Fgen *g;

	n->dirty = 1;
	n->attr |= Aarchive;
	n->mtime = n->atime = f->now();
	n->vers++;
	if(!n->gone && (g = fatgen(f, n->loc, 1)) != nil)
		g->vers = n->vers;
	return 0;
}

long
fatwrite(Fat *f, Fnode *n, void *buf, long cnt, vlong off)
{
	vlong end;

	if(n->isdir){
		werrstr("file is a directory");
		return -1;
	}
	if(off < 0 || cnt < 0){
		werrstr("bad offset");
		return -1;
	}
	if(cnt == 0)
		return 0;
	end = off + cnt;
	if(end < off || end > 0xFFFFFFFFLL){
		werrstr("file too big");
		return -1;
	}
	if(!n->gone && fatgen(f, n->loc, 1) == nil)
		return -1;
	if(fatbegin(f) < 0)
		return -1;
	if(end > n->size && extend(f, n, off, end) < 0)
		return -1;
	if(rw(f, n, 1, buf, cnt, off) < 0)
		return -1;
	if(end > n->size)
		n->size = end;
	touched(f, n);
	return cnt;
}

int
fatresize(Fat *f, Fnode *n, vlong len)
{
	u32 c, next, keep;
	int r;

	if(n->isdir){
		werrstr("file is a directory");
		return -1;
	}
	if(len < 0){
		werrstr("bad length");
		return -1;
	}
	if(len > 0xFFFFFFFFLL){
		werrstr("file too big");
		return -1;
	}
	if(len == n->size)
		return 0;
	if(!n->gone && fatgen(f, n->loc, 1) == nil)
		return -1;
	if(fatbegin(f) < 0)
		return -1;
	if(len > n->size){
		if(extend(f, n, len, len) < 0)
			return -1;
		n->size = len;
		touched(f, n);
		return 0;
	}
	/* shorter: the entry says so on the disk, and the chain ends, before the clusters are free */
	if(fatlink(f) < 0)
		return -1;
	next = 0;
	c = 0;
	if(len == 0){
		next = n->clus;
		n->clus = 0;
	}else{
		keep = (len-1)/f->cluslen;
		if((r = fatclus(f, n, keep, &c)) < 0)
			return -1;
		if(r == 0)
			return fatcorrupt(f, "a file longer than its chain");
		if(getent(f, c, &next) < 0)
			return -1;
		if(next == Ceoc)
			next = 0;
		else if(next == Cfree || next == Cbad)
			return fatcorrupt(f, "a chain with a free cluster, or no end");
	}
	n->cc = 0;
	n->size = len;
	touched(f, n);
	if(!n->gone && (fatput1(f, n) < 0 || fatwriteblks(f, 1) < 0 || fatwriteblks(f, 0) < 0))
		return -1;
	if(next == 0)
		return 0;
	if(c != 0 && (setent(f, c, Ceoc) < 0 || fatwriteblks(f, 1) < 0)){
		f->bad = 1;
		return -1;
	}
	if(fatfreechain(f, next, 0) < 0)
		return -1;
	return fatwriteblks(f, 1);
}

int
fatsettime(Fat *f, Fnode *n, u32 mtime)
{
	if(n->isroot)
		return 0;	/* it has no entry to keep one in */
	if(fatbegin(f) < 0)
		return -1;
	n->mtime = mtime;
	n->dirty = 1;
	return 0;
}

int
fatsetrdonly(Fat *f, Fnode *n, int on)
{
	if(n->isdir || on == ((n->attr & Ardonly) != 0))
		return 0;
	if(fatbegin(f) < 0)
		return -1;
	n->attr = on ? n->attr | Ardonly : n->attr & ~Ardonly;
	n->dirty = 1;
	return 0;
}

/* nodes */

Fgen*
fatgen(Fat *f, u64 loc, int make)
{
	Fgen *g;

	for(g = f->gen[loc % Fnhash]; g != nil; g = g->next)
		if(g->loc == loc)
			return g;
	if(!make)
		return nil;
	if((g = mallocz(sizeof *g, 1)) == nil){
		werrstr("out of memory");
		return nil;
	}
	g->loc = loc;
	g->next = f->gen[loc % Fnhash];
	f->gen[loc % Fnhash] = g;
	return g;
}

Fnode*
fatref(Fnode *n)
{
	n->ref++;
	return n;
}

void
fatput(Fat *f, Fnode *n)
{
	Fnode *p, **l;

	for(; n != nil; n = p){
		if(--n->ref > 0)
			return;
		if(n->gone){
			if(n->to != 0 && setent(f, n->from, n->to) < 0)
				f->bad = 1;
			if(n->clus != 0 && !f->bad && fatfreechain(f, n->clus, n->isdir) < 0)
				f->bad = 1;
			f->ngone--;
		}else{
			if(n->dirty)
				fatsync(f);
			for(l = &f->hash[n->loc % Fnhash]; *l != n; l = &(*l)->next)
				;
			*l = n->next;
		}
		p = n->parent;
		if(n->gone){
			free(n);
			fatsync(f);	/* with the clusters free, the volume may be clean */
		}else
			free(n);
	}
}

int
fatlink(Fat *f)
{
	Fnode *n;
	int i, any;

	any = 0;
	for(i = 0; i < Fnhash; i++)
		for(n = f->hash[i]; n != nil; n = n->next){
			if(n->to == 0)
				continue;
			if(!any++ && fatwriteblks(f, 1) < 0)
				return -1;
			if(setent(f, n->from, n->to) < 0){
				f->bad = 1;
				return -1;
			}
			n->to = 0;
		}
	return 0;
}

int
fatput1(Fat *f, Fnode *n)
{
	Fblk *b;
	uchar *p;
	u32 per;

	if(n->isroot || n->gone){
		n->dirty = 0;
		return 0;
	}
	per = f->secsize / Fentsz;
	if((b = fatblk(f, n->loc / per, 0)) == nil){
		f->bad = 1;
		return -1;
	}
	p = b->data + n->loc%per * Fentsz;
	p[11] = n->attr;
	fatputtime(p+24, p+22, n->mtime);
	fatputtime(p+18, nil, n->atime);
	if(f->type == 32)
		PUT16(p+20, n->clus>>16);
	PUT16(p+26, n->clus);
	PUT32(p+28, n->size);
	b->dirty = 1;
	n->dirty = 0;
	return 0;
}

/* FSInfo's count of free clusters and where to look: only hints, so written when they're handy */
static void
putinfo(Fat *f)
{
	uchar *s;

	if(!f->infochanged || f->infosec == 0 || (s = malloc(f->secsize)) == nil)
		return;
	f->infochanged = 0;
	if(f->io(f, 0, s, f->secsize, (vlong)f->infosec * f->secsize) == 0 &&
	   GET32(s) == 0x41615252 && GET32(s+484) == 0x61417272){
		PUT32(s+488, f->nfree);
		PUT32(s+492, f->hint);
		if(put(f, s, f->secsize, (vlong)f->infosec * f->secsize) < 0)
			f->bad = 1;
	}
	free(s);
}

int
fatsync(Fat *f)
{
	Fnode *n;
	int i;

	if(f->rdonly || !f->marked)
		return 0;
	if(!f->bad && fatlink(f) < 0)
		return -1;
	for(i = 0; i < Fnhash && !f->bad; i++)
		for(n = f->hash[i]; n != nil && !f->bad; n = n->next)
			if(n->dirty)
				fatput1(f, n);
	if(f->bad){
		werrstr("file system damaged: no changes");
		return -1;
	}
	if(fatwriteblks(f, 1) < 0 || fatwriteblks(f, 0) < 0)
		return -1;
	putinfo(f);
	if(barrier(f) < 0)	/* a write of file data alone changes none of those blocks */
		return -1;
	if(f->ngone > 0)
		return 0;	/* clusters still in use that no entry has */
	if(f->bad || setclean(f, 1) < 0){
		f->bad = 1;
		return -1;
	}
	f->marked = 0;
	return 0;
}

/* times: FAT's are days and two seconds, from 1980 to 2107 */

static vlong
days(int y, int m, int d)
{
	vlong era, yoe, doy;

	y -= m <= 2;
	era = y / 400;
	yoe = y - era*400;
	doy = (153*(m + (m > 2 ? -3 : 9)) + 2)/5 + d-1;
	return era*146097 + yoe*365 + yoe/4 - yoe/100 + doy - 719468;
}

u32
fatgettime(uint date, uint time)
{
	int m, d;

	m = date>>5 & 15;
	d = date & 31;
	if(m < 1 || m > 12 || d < 1)
		return 0;
	return days(1980 + (date>>9), m, d)*86400 + (time>>11)*3600 + (time>>5 & 63)*60 + (time & 31)*2;
}

void
fatputtime(uchar *date, uchar *time, u32 t)
{
	uint v;
	vlong z, doe, yoe, doy, mp;
	int y, m, d;

	if(t < 315532800)	/* 1980 */
		t = 315532800;
	z = t/86400 + 719468;
	doe = z % 146097;
	yoe = (doe - doe/1460 + doe/36524 - doe/146096) / 365;
	doy = doe - (365*yoe + yoe/4 - yoe/100);
	mp = (5*doy + 2) / 153;
	d = doy - (153*mp + 2)/5 + 1;
	m = mp < 10 ? mp + 3 : mp - 9;
	y = yoe + z/146097*400 + (m <= 2);
	if(y > 2107)
		y = 2107;
	v = (y-1980)<<9 | m<<5 | d;
	PUT16(date, v);
	if(time != nil){
		t %= 86400;
		v = t/3600<<11 | (t/60%60)<<5 | t%60/2;
		PUT16(time, v);
	}
}

/* the volume */

static int
notfat(void)
{
	werrstr("not a FAT file system");
	return -1;
}

static int
open1(Fat *f)
{
	uchar b[512], *s;
	u32 rsvd, tot, rootsecs, n;
	u64 ents;
	int clean;

	if(f->io(f, 0, b, sizeof b, 0) < 0)
		return -1;
	if(b[510] != 0x55 || b[511] != 0xAA)
		return notfat();
	f->secsize = GET16(b+11);
	f->clussec = b[13];
	rsvd = GET16(b+14);
	f->nfat = b[16];
	f->rootent = GET16(b+17);
	tot = GET16(b+19) != 0 ? (u32)GET16(b+19) : GET32(b+32);
	f->fatlen = GET16(b+22) != 0 ? (u32)GET16(b+22) : GET32(b+36);
	if((f->secsize != 512 && f->secsize != 1024 && f->secsize != 2048 && f->secsize != 4096) ||
	   f->clussec == 0 || (f->clussec & (f->clussec-1)) != 0 || rsvd == 0 || f->nfat == 0 ||
	   f->fatlen == 0 || tot == 0 || f->rootent % (f->secsize/Fentsz) != 0)
		return notfat();
	f->cluslen = f->clussec * f->secsize;
	rootsecs = f->rootent * Fentsz / f->secsize;
	if((u64)rsvd + (u64)f->nfat*f->fatlen + rootsecs >= tot)
		return notfat();
	f->fatsec = rsvd;
	f->rootsec = rsvd + f->nfat*f->fatlen;
	f->datasec = f->rootsec + rootsecs;
	f->nclus = (tot - f->datasec) / f->clussec;
	if(f->nclus == 0)
		return notfat();
	f->type = f->nclus < 4085 ? 12 : f->nclus < 65525 ? 16 : 32;
	if(f->length != 0 && (vlong)tot * f->secsize > f->length){
		werrstr("the FAT file system is longer than its partition");
		return -1;
	}
	f->curfat = 0;
	f->mirror = 1;
	f->infosec = 0;
	f->nfree = ~0U;
	f->hint = 2;
	if(f->type == 32){
		if(GET16(b+17) != 0 || GET16(b+22) != 0 || GET16(b+42) != 0)
			return notfat();	/* (the last is its version) */
		if(b[40] & 0x80){
			f->mirror = 0;
			f->curfat = b[40] & 15;
			if(f->curfat >= f->nfat)
				return notfat();
		}
		f->rootclus = GET32(b+44);
		if(f->nclus > 0x0FFFFFF5)
			f->nclus = 0x0FFFFFF5;
		f->infosec = GET16(b+48);
		if(f->infosec >= rsvd)
			f->infosec = 0;
	}else if(f->rootent == 0 || GET16(b+22) == 0)
		return notfat();
	ents = (u64)f->fatlen * f->secsize * 8 / f->type;
	if(ents < 3)
		return notfat();
	if(f->nclus > ents-2)
		f->nclus = ents-2;
	if(f->type == 32 && !isclus(f, f->rootclus))
		return notfat();

	if((f->zero = mallocz(f->cluslen, 1)) == nil || (f->root = mallocz(sizeof *f->root, 1)) == nil){
		werrstr("out of memory");
		return -1;
	}
	f->root->isroot = f->root->isdir = 1;
	f->root->ref = 1;
	f->root->parent = nil;
	f->root->attr = Adir;
	f->root->clus = f->rootclus;
	strecpy(f->root->name, f->root->name + sizeof f->root->name, "/");
	f->hash[0] = f->root;
	if(f->infosec != 0){
		if((s = malloc(f->secsize)) == nil){
			werrstr("out of memory");
			return -1;
		}
		if(f->io(f, 0, s, f->secsize, (vlong)f->infosec * f->secsize) < 0 ||
		   GET32(s) != 0x41615252 || GET32(s+484) != 0x61417272)
			f->infosec = 0;
		else{
			n = GET32(s+488);
			if(n <= f->nclus)
				f->nfree = n;
			n = GET32(s+492);
			if(isclus(f, n))
				f->hint = n;
		}
		free(s);
	}
	if((clean = getclean(f)) < 0)
		return -1;
	f->wasdirty = !clean;
	return 0;
}

int
fatopen(Fat *f)
{
	if(open1(f) < 0){
		fatclose(f);
		return -1;
	}
	return 0;
}

int
fatchecknode(Fat *f)
{
	Fnode *n;
	int i;

	for(i = 0; i < Fnhash; i++)
		for(n = f->hash[i]; n != nil; n = n->next)
			if(n != f->root || n->ref != 1)
				return -1;
	return 0;
}

void
fatclose(Fat *f)
{
	Fgen *g;
	int i, j;

	fatsync(f);
	for(i = 0; i < Fnset; i++)
		for(j = 0; j < Fnway; j++){
			free(f->blk[i][j].data);
			f->blk[i][j].data = nil;
			f->blk[i][j].valid = 0;
		}
	for(i = 0; i < Fnhash; i++){
		while((g = f->gen[i]) != nil){
			f->gen[i] = g->next;
			free(g);
		}
		f->hash[i] = nil;
	}
	free(f->root);
	free(f->zero);
	f->root = nil;
	f->zero = nil;
}
