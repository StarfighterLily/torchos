#include <u.h>
#include <libc.h>
#include "ash.h"

/*
 * index.c: where each block is in the arena (docs/storage.md, "Byte by
 * byte"): a hash table in a file of its own, a 40-byte slot per block,
 * found by linear probing from its hash's first 8 bytes; the places of
 * the root blocks after it. It's only a guide: each place it gives is
 * checked against the arena (blockat), and blocks the arena holds past
 * where the index says it's complete are found by a scan (indexcatchup).
 * So it can always be made again from the arena alone (indexrebuild).
 */

static char Indexmagic[] = "torch ash index\n";

static uvlong
tableend(uvlong nslot)
{
	return Indexhdr + nslot * Slotsize;
}

/* a new index in file, of nslot empty slots and no roots: its fd */
int
indexcreate(Arena *a, char *file, uvlong nslot)
{
	static uchar zero[Slotsize * 1024];
	uchar h[Indexhdr];
	uvlong o, n;
	int fd;

	if((fd = create(file, ORDWR, 0600)) < 0)
		return -1;
	memset(h, 0, sizeof h);
	memmove(h, Indexmagic, 16);
	memmove(h+16, a->id, Idlen);
	p64(h+32, nslot);
	p64(h+48, a->end);
	if(pwrite(fd, h, Indexhdr, 0) != Indexhdr)
		goto bad;
	for(o = Indexhdr; o < tableend(nslot); o += n){
		n = tableend(nslot) - o;
		if(n > sizeof zero)
			n = sizeof zero;
		if(pwrite(fd, zero, n, o) != (long)n)
			goto bad;
	}
	return fd;
bad:
	close(fd);
	remove(file);
	return -1;
}

int
indexload(Arena *a)
{
	uchar h[Indexhdr];
	uvlong *roots, nslot, nused, end;
	int fd, i, nroot;
	Dir d;

	roots = nil;
	if((fd = open(a->ifile, a->lockfd >= 0 ? ORDWR : OREAD)) < 0)
		return -1;
	if(pread(fd, h, Indexhdr, 0) != Indexhdr || memcmp(h, Indexmagic, 16) != 0){
		werrstr("not an index");
		goto bad;
	}
	if(memcmp(h+16, a->id, Idlen) != 0){
		werrstr("another arena's index");
		goto bad;
	}
	nslot = g64(h+32);
	nused = g64(h+40);
	end = g64(h+48);
	nroot = g32(h+56);
	if(nslot < Minslots || (nslot & (nslot-1)) != 0 || nused > nslot || end < Arenahdr || nroot > 1<<20){
		werrstr("index damaged");
		goto bad;
	}
	if(dirfstat(fd, &d) < 0)
		goto bad;
	if((uvlong)d.length < tableend(nslot) + nroot*8){
		werrstr("index cut short");
		goto bad;
	}
	if((roots = malloc((nroot+1) * sizeof *roots)) == nil)
		goto bad;
	for(i = 0; i < nroot; i++){
		if(pread(fd, h, 8, tableend(nslot) + i*8) != 8)
			goto bad;
		roots[i] = g64(h);
	}
	if(a->ifd >= 0)
		close(a->ifd);
	free(a->roots);
	a->ifd = fd;
	a->nslot = nslot;
	a->nused = nused;
	a->end = end;
	a->roots = roots;
	a->nroot = nroot;
	a->iqid = d.qid;
	return 0;
bad:
	free(roots);
	close(fd);
	return -1;
}

int
indexwritehdr(Arena *a)
{
	uchar h[Indexhdr];

	memset(h, 0, sizeof h);
	memmove(h, Indexmagic, 16);
	memmove(h+16, a->id, Idlen);
	p64(h+32, a->nslot);
	p64(h+40, a->nused);
	p64(h+48, a->end);
	p32(h+56, a->nroot);
	if(pwrite(a->ifd, h, Indexhdr, 0) != Indexhdr)
		return -1;
	return 0;
}

int
indexwriteroots(Arena *a)
{
	uchar b[8];
	int i;

	for(i = 0; i < a->nroot; i++){
		p64(b, a->roots[i]);
		if(pwrite(a->ifd, b, 8, tableend(a->nslot) + i*8) != 8)
			return -1;
	}
	return 0;
}

vlong
indexfind(Arena *a, uchar *hash)
{
	uchar s[Slotsize];
	uvlong i, k, off;

	i = g64(hash) & (a->nslot-1);
	for(k = 0; k < a->nslot; k++){
		if(pread(a->ifd, s, Slotsize, Indexhdr + i*Slotsize) != Slotsize)
			return -1;
		if((off = g64(s+32)) == 0)
			return -1;
		if(memcmp(s, hash, Hashsize) == 0 && blockat(a, off, hash))
			return off;
		i = (i+1) & (a->nslot-1);
	}
	return -1;
}

/*
 * hash at off in the table of fd: in its slot if it has one (one the
 * index had wrong, since it's put only when not found), or the first
 * empty one. 1 if that was a slot more in use.
 */
static int
slotput(int fd, uvlong nslot, uchar *hash, uvlong off)
{
	uchar s[Slotsize];
	uvlong i, k;
	int new;

	i = g64(hash) & (nslot-1);
	for(k = 0; k < nslot; k++){
		if(pread(fd, s, Slotsize, Indexhdr + i*Slotsize) != Slotsize)
			return -1;
		new = g64(s+32) == 0;
		if(new || memcmp(s, hash, Hashsize) == 0){
			memmove(s, hash, Hashsize);
			p64(s+32, off);
			if(pwrite(fd, s, Slotsize, Indexhdr + i*Slotsize) != Slotsize)
				return -1;
			return new;
		}
		i = (i+1) & (nslot-1);
	}
	werrstr("index full");
	return -1;
}

/* the index again, twice the size, as INDEX.new renamed over it */
static int
grow(Arena *a)
{
	static uchar s[Slotsize * 256];
	uvlong i, j, n, nslot, nused;
	char *new, *base;
	int fd, r;
	Dir d;

	nslot = a->nslot * 2;
	if((new = smprint("%s.new", a->ifile)) == nil)
		return -1;
	if((fd = indexcreate(a, new, nslot)) < 0){
		free(new);
		return -1;
	}
	nused = 0;
	for(i = 0; i < a->nslot; i += n){
		n = a->nslot - i;
		if(n > sizeof s / Slotsize)
			n = sizeof s / Slotsize;
		if(pread(a->ifd, s, n*Slotsize, Indexhdr + i*Slotsize) != (long)(n*Slotsize))
			goto bad;
		for(j = 0; j < n; j++)
			if(g64(s + j*Slotsize + 32) != 0){
				if((r = slotput(fd, nslot, s + j*Slotsize, g64(s + j*Slotsize + 32))) < 0)
					goto bad;
				nused += r;
			}
	}
	close(a->ifd);
	a->ifd = fd;
	a->nslot = nslot;
	a->nused = nused;
	if(indexwriteroots(a) < 0 || indexwritehdr(a) < 0)
		goto bad1;
	/*
	 * Hearth won't rename over a file: the old one goes first. A crash
	 * between leaves no index, which a writer makes again from the arena.
	 */
	base = strrchr(a->ifile, '/');
	base = base != nil ? base+1 : a->ifile;
	nulldir(&d);
	d.name = base;
	if(remove(a->ifile) < 0 || dirwstat(new, &d) < 0)
		goto bad1;
	if(dirfstat(fd, &d) == 0)
		a->iqid = d.qid;
	free(new);
	return 0;
bad:
	close(fd);
bad1:
	remove(new);
	free(new);
	return -1;
}

int
indexadd(Arena *a, uchar *hash, uvlong off)
{
	int r;

	if((r = slotput(a->ifd, a->nslot, hash, off)) < 0)
		return -1;
	a->nused += r;
	if(a->nused * 2 > a->nslot)
		return grow(a);
	return 0;
}

static int
catchblock(Arena *a, uvlong off, int type, uchar *hash, uchar *data, int n, void *arg)
{
	USED(data);
	USED(n);
	a->end = off;		/* so blockat takes what's before it */
	if(indexfind(a, hash) < 0 && indexadd(a, hash, off) < 0)
		return -1;
	if(type == Troot && arenaroot(a, off) < 0)
		return -1;
	(*(int*)arg)++;
	return 0;
}

/*
 * The slots in use, counted. The header's count is written only with
 * the end, at a sync, so the slots of blocks written after the last
 * one (by a snapshot that failed, or a crash) were never counted, and
 * a catch-up finding them already in the table can't tell.
 */
static int
indexcount(Arena *a)
{
	static uchar s[Slotsize * 256];
	uvlong i, j, n, used;

	used = 0;
	for(i = 0; i < a->nslot; i += n){
		n = a->nslot - i;
		if(n > sizeof s / Slotsize)
			n = sizeof s / Slotsize;
		if(pread(a->ifd, s, n*Slotsize, Indexhdr + i*Slotsize) != (long)(n*Slotsize))
			return -1;
		for(j = 0; j < n; j++)
			used += g64(s + j*Slotsize + 32) != 0;
	}
	a->nused = used;
	return 0;
}

/* what the arena holds past where the index ends, put in it */
int
indexcatchup(Arena *a)
{
	vlong end;
	int n;

	n = 0;
	if((end = arenascan(a, a->end, catchblock, &n)) < 0)
		return -1;
	a->end = end;
	if(n > 0 && (indexcount(a) < 0 || arenasync(a) < 0))
		return -1;
	return 0;
}

int
indexrebuild(Arena *a)
{
	int fd;

	a->end = Arenahdr;
	a->nroot = 0;
	if((fd = indexcreate(a, a->ifile, Minslots)) < 0)
		return -1;
	if(a->ifd >= 0)
		close(a->ifd);
	a->ifd = fd;
	a->nslot = Minslots;
	a->nused = 0;
	if(indexwritehdr(a) < 0)
		return -1;
	if(indexcatchup(a) < 0)
		return -1;
	return arenasync(a);
}
