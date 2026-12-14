#include <u.h>
#include <libc.h>
#include <flate.h>
#include <sec.h>
#include "ash.h"

/*
 * arena.c: Ash's arena (docs/storage.md, "Ash", "Byte by byte"): a
 * header, then blocks appended one after another and never changed.
 * Each is checked as it's read: its id, its type, and the hash of what
 * it holds, so a block cut short by a crash, or one of an earlier arena
 * on a partition used again, is never taken for one. The index
 * (index.c) says where blocks are; the arena is the truth.
 */

static char Arenamagic[] = "torch ash arena\n";
static uchar wbuf[Bhdr + Blocksize];	/* a block as written */
static uchar rbuf[Bhdr + Blocksize];	/* and as read */
static uchar zbuf[Blocksize];		/* deflated */

u32
g32(uchar *p)
{
	return p[0] | p[1]<<8 | p[2]<<16 | (u32)p[3]<<24;
}

uvlong
g64(uchar *p)
{
	return g32(p) | (uvlong)g32(p+4)<<32;
}

void
p32(uchar *p, u32 v)
{
	p[0] = v;
	p[1] = v>>8;
	p[2] = v>>16;
	p[3] = v>>24;
}

void
p64(uchar *p, uvlong v)
{
	p32(p, v);
	p32(p+4, v>>32);
}

void
blockhash(int type, uchar *data, int n, uchar *hash)
{
	crypto_blake2b_ctx c;
	uchar t;

	t = type;
	crypto_blake2b_init(&c, Hashsize);
	crypto_blake2b_update(&c, &t, 1);
	crypto_blake2b_update(&c, data, n);
	crypto_blake2b_final(&c, hash);
}

/* the lock: INDEX.lock, exclusive-use, held open while writing */
static int
lockarena(Arena *a)
{
	char *f, err[ERRMAX];
	int fd;

	if((f = smprint("%s.lock", a->ifile)) == nil)
		return -1;
	if((fd = open(f, ORDWR)) < 0)
		fd = create(f, ORDWR, DMEXCL|0600);
	if(fd < 0){
		errstr(err, sizeof err);
		/* Hearth's word for it, and lib9p servers' (ramfs) */
		if(strstr(err, "exclusive") != nil || strstr(err, "in use") != nil)
			werrstr("%s: in use", a->file);
		else
			werrstr("%s: %s", f, err);
		free(f);
		return -1;
	}
	free(f);
	a->lockfd = fd;
	return 0;
}

/* Memory to deflate into, and to inflate from: a block at most */
typedef struct Mem Mem;
struct Mem {
	uchar	*p;
	int	n;
	int	max;
};

static int
memwr(void *v, void *buf, int n)
{
	Mem *m;

	m = v;
	if(m->n + n > m->max){
		werrstr("no smaller");
		return -1;
	}
	memmove(m->p + m->n, buf, n);
	m->n += n;
	return n;
}

static int
memrd(void *v, void *buf, int n)
{
	Mem *m;

	m = v;
	if(n > m->max - m->n)
		n = m->max - m->n;
	memmove(buf, m->p + m->n, n);
	m->n += n;
	return n;
}

static int
memget(void *v)
{
	Mem *m;

	m = v;
	if(m->n >= m->max)
		return -1;
	return m->p[m->n++];
}

/* deflated into out if that's smaller: its length, or -1 */
static int
squeeze(uchar *in, int n, uchar *out)
{
	Mem r, w;

	r = (Mem){in, 0, n};
	w = (Mem){out, 0, n - 1};
	if(deflate(&w, memwr, 6, &r, memrd) < 0)
		return -1;
	return w.n;
}

static int
unsqueeze(uchar *in, int n, uchar *out, int len)
{
	Mem r, w;

	r = (Mem){in, 0, n};
	w = (Mem){out, 0, len};
	if(inflate(&w, memwr, &r, memget) < 0 || w.n != len){
		werrstr("doesn't inflate");
		return -1;
	}
	return 0;
}

/*
 * The block at off, into buf (which holds Bhdr+Blocksize): its data's
 * length, with *type and hash set; -1 if there's no good block there.
 */
static int
getblock(Arena *a, uvlong off, int *type, uchar *hash, uchar *buf, int *stored)
{
	uchar h[Hashsize];
	int t, c, ns, n;

	if(a->size != 0 && off + Bhdr > a->size)
		goto none;
	if(pread(a->fd, rbuf, Bhdr, off) != Bhdr || memcmp(rbuf, a->id, 8) != 0)
		goto none;
	t = rbuf[8];
	c = rbuf[9];
	ns = g32(rbuf+12);
	n = g32(rbuf+16);
	if(t < Tdata || t > Troot || c > Cdeflate || ns > Blocksize || n > Blocksize || (c == Cnone && ns != n))
		goto none;
	if(a->size != 0 && off + Bhdr + ns > a->size)
		goto none;
	if(pread(a->fd, rbuf + Bhdr, ns, off + Bhdr) != ns)
		goto none;
	if(c == Cdeflate){
		if(unsqueeze(rbuf + Bhdr, ns, buf, n) < 0)
			goto none;
	}else
		memmove(buf, rbuf + Bhdr, n);
	blockhash(t, buf, n, h);
	if(memcmp(h, rbuf+20, Hashsize) != 0)
		goto none;
	*type = t;
	*stored = ns;
	memmove(hash, h, Hashsize);
	return n;
none:
	werrstr("no block at %llu", off);
	return -1;
}

/*
 * Every good block from off on, to f; the arena's end, where the
 * first that isn't good is; -1 if f fails.
 */
vlong
arenascan(Arena *a, uvlong off, int (*f)(Arena*, uvlong, int, uchar*, uchar*, int, void*), void *arg)
{
	static uchar data[Blocksize];
	uchar hash[Hashsize];
	int n, type, ns;

	while((n = getblock(a, off, &type, hash, data, &ns)) >= 0){
		if(f != nil && f(a, off, type, hash, data, n, arg) < 0)
			return -1;
		off += Bhdr + ns;
	}
	return off;
}

/* the block at off, which must be before the end: its length */
int
arenareadat(Arena *a, uvlong off, int *type, uchar *hash, uchar *buf)
{
	int ns;

	if(a->rfd >= 0){
		/* another machine's: off is which root */
		if(off >= (uvlong)a->nroot){
			werrstr("no root %llu", off);
			return -1;
		}
		memmove(hash, a->rhash + off*Hashsize, Hashsize);
		*type = Troot;
		return arenaread(a, hash, Troot, buf, Blocksize);
	}
	if(off < Arenahdr || off >= a->end){
		werrstr("no block at %llu", off);
		return -1;
	}
	return getblock(a, off, type, hash, buf, &ns);
}

/* is the block at off the one with this hash? */
int
blockat(Arena *a, uvlong off, uchar *hash)
{
	uchar h[Bhdr];

	if(off < Arenahdr || off >= a->end)
		return 0;
	if(pread(a->fd, h, Bhdr, off) != Bhdr)
		return 0;
	return memcmp(h, a->id, 8) == 0 && memcmp(h+20, hash, Hashsize) == 0;
}

int
arenaformat(char *file, char *ifile, uvlong size)
{
	uchar h[Arenahdr + Bhdr];
	Arena a;
	Dir d;
	int fd;

	memset(&a, 0, sizeof a);
	a.file = file;
	a.ifile = ifile;
	a.ifd = a.rfd = -1;
	if(lockarena(&a) < 0)
		return -1;
	if((fd = open(file, ORDWR)) >= 0){
		if(dirfstat(fd, &d) < 0)
			goto bad;
		if(pread(fd, h, 16, 0) == 16 && memcmp(h, Arenamagic, 16) == 0){
			werrstr("%s: already an arena", file);
			goto bad;
		}
		/* a partition is as big as it is; a file must be empty, not something else's */
		if(d.type == 'S'){
			if(size == 0 || size > (uvlong)d.length)
				size = d.length;
		}else if(d.length != 0){
			werrstr("%s: not empty", file);
			goto bad;
		}
	}else if((fd = create(file, ORDWR, 0600)) < 0)
		goto bad;
	if(size != 0 && size < Arenahdr + Bhdr){
		werrstr("%s: too small", file);
		goto bad;
	}
	memset(h, 0, sizeof h);
	memmove(h, Arenamagic, 16);
	p32(h+16, 1);
	if(genrandom(a.id, Idlen) < 0)
		goto bad;
	memmove(h+20, a.id, Idlen);
	p64(h+36, size);
	/* and a block's header of zeros after it, in case it's written over another */
	if(pwrite(fd, h, sizeof h, 0) != sizeof h || fsync(fd) < 0)
		goto bad;
	a.fd = fd;
	a.end = Arenahdr;
	a.size = size;
	if((a.ifd = indexcreate(&a, ifile, Minslots)) < 0)
		goto bad;
	if(fsync(a.ifd) < 0)
		goto bad;
	close(a.ifd);
	close(fd);
	close(a.lockfd);
	return 0;
bad:
	if(a.ifd >= 0)
		close(a.ifd);
	if(fd >= 0)
		close(fd);
	close(a.lockfd);
	return -1;
}

Arena*
arenaopen(char *file, char *ifile, int write)
{
	uchar h[Arenahdr];
	Arena *a;
	char *p;
	Dir d;
	int i, r;

	if((a = mallocz(sizeof *a, 1)) == nil)
		return nil;
	a->fd = a->ifd = a->lockfd = a->rfd = -1;
	a->file = strdup(file);
	a->ifile = strdup(ifile);
	if(a->file == nil || a->ifile == nil)
		goto bad;
	for(i = 0; i < Ncache; i++)
		a->cache[i].n = -1;
	if(write && lockarena(a) < 0)
		goto bad;
	/* a prune cut short once its new arena was whole: put in place */
	if(write && pruneresume(file) < 0)
		goto bad;
	if((a->fd = open(file, write ? ORDWR : OREAD)) < 0){
		if(!write && (p = smprint("%s.prune", file)) != nil){
			if(dirstat(p, &d) == 0)
				werrstr("%s: a prune not finished (a writer finishes it: ash index)", file);
			free(p);
		}
		goto bad;
	}
	if(dirfstat(a->fd, &d) < 0)
		goto bad;
	a->dev = d.type == 'S';
	d.name = d.uid = d.gid = d.muid = nil;	/* dirfstat's, gone at the next */
	/* a prune cut short on a partition: its new arena written there first */
	if(write && a->dev && pruneresumedev(a) < 0)
		goto bad;
	if(pread(a->fd, h, Arenahdr, 0) != Arenahdr || memcmp(h, Arenamagic, 16) != 0 || g32(h+16) != 1){
		werrstr("%s: not an arena", file);
		goto bad;
	}
	memmove(a->id, h+20, Idlen);
	a->size = g64(h+36);
	r = indexload(a);
	/* a prune cut short between the arena's rename and the index's */
	if(r < 0 && write && pruneadopt(a) == 0)
		r = indexload(a);
	if(r == 0 && !a->dev && a->end > (uvlong)d.length){
		werrstr("says the arena is longer than it is");
		r = -1;
	}
	if(r < 0){
		if(!write){
			werrstr("%s: %r (ash index makes it again)", ifile);
			goto bad;
		}
		if(indexrebuild(a) < 0)
			goto bad;
	}else if(write && indexcatchup(a) < 0)
		goto bad;
	return a;
bad:
	arenaclose(a);
	return nil;
}

void
arenaclose(Arena *a)
{
	int i;

	if(a == nil)
		return;
	if(a->fd >= 0)
		close(a->fd);
	if(a->ifd >= 0)
		close(a->ifd);
	if(a->lockfd >= 0)
		close(a->lockfd);
	if(a->rfd >= 0)
		close(a->rfd);
	free(a->rhash);
	free(a->source);
	for(i = 0; i < Ncache; i++)
		free(a->cache[i].data);
	free(a->roots);
	free(a->file);
	free(a->ifile);
	free(a);
}

vlong
arenablock(Arena *a, uchar *hash)
{
	return indexfind(a, hash);
}

/* the block stored, unless it already is; hash set either way */
int
arenawrite(Arena *a, int type, uchar *data, int n, uchar *hash)
{
	uchar *s;
	int ns, c;

	if(n > Blocksize){
		werrstr("block too big");
		return -1;
	}
	blockhash(type, data, n, hash);
	if(a->rfd >= 0)
		return rwrite(a, type, data, n, hash);
	if(indexfind(a, hash) >= 0)
		return 0;
	s = data;
	ns = n;
	c = Cnone;
	if(type != Tpointer && n > 64 && (ns = squeeze(data, n, zbuf)) >= 0){
		s = zbuf;
		c = Cdeflate;
	}else
		ns = n;
	if(a->size != 0 && a->end + Bhdr + ns > a->size){
		werrstr("arena full");
		return -1;
	}
	memset(wbuf, 0, Bhdr);
	memmove(wbuf, a->id, 8);
	wbuf[8] = type;
	wbuf[9] = c;
	p32(wbuf+12, ns);
	p32(wbuf+16, n);
	memmove(wbuf+20, hash, Hashsize);
	memmove(wbuf+Bhdr, s, ns);
	if(pwrite(a->fd, wbuf, Bhdr + ns, a->end) != Bhdr + ns)
		return -1;
	if(indexadd(a, hash, a->end) < 0)
		return -1;
	a->end += Bhdr + ns;
	a->nwrite++;
	return 0;
}

/*
 * The block with this hash and type, from one arena into another as it's
 * stored there (not deflated again), unless it's there already.
 */
int
arenacopy(Arena *from, uchar *hash, int type, Arena *to)
{
	static uchar data[Blocksize];
	uchar h[Hashsize];
	vlong off;
	int t, ns;

	if(indexfind(to, hash) >= 0)
		return 0;
	if((off = indexfind(from, hash)) < 0){
		werrstr("block %s not in the arena", hashfmt(hash));
		return -1;
	}
	if(getblock(from, off, &t, h, data, &ns) < 0 || memcmp(h, hash, Hashsize) != 0){
		werrstr("block %s damaged", hashfmt(hash));
		return -1;
	}
	if(t != type){
		werrstr("block %s: wrong type", hashfmt(hash));
		return -1;
	}
	if(to->size != 0 && to->end + Bhdr + ns > to->size){
		werrstr("arena full");
		return -1;
	}
	/* rbuf holds it as stored: only the id changes */
	memmove(rbuf, to->id, 8);
	if(pwrite(to->fd, rbuf, Bhdr + ns, to->end) != Bhdr + ns)
		return -1;
	if(indexadd(to, hash, to->end) < 0)
		return -1;
	to->end += Bhdr + ns;
	to->nwrite++;
	return 0;
}

/* a block by its hash, of this type, into buf: its length */
int
arenaread(Arena *a, uchar *hash, int type, uchar *buf, int max)
{
	static uchar data[Blocksize];
	uchar h[Hashsize];
	Cblock *c, *old;
	vlong off;
	int i, n, t, ns;

	old = &a->cache[0];
	for(i = 0; i < Ncache; i++){
		c = &a->cache[i];
		if(c->n >= 0 && c->type == type && memcmp(c->hash, hash, Hashsize) == 0)
			goto found;
		if(c->used < old->used)
			old = c;
	}
	if(a->rfd >= 0){
		/* the far end checks the hash and the type as below */
		if((n = rread(a, hash, type, data, Blocksize)) < 0)
			return -1;
		blockhash(type, data, n, h);
		if(memcmp(h, hash, Hashsize) != 0){
			werrstr("block %s damaged", hashfmt(hash));
			return -1;
		}
		goto got;
	}
	if((off = indexfind(a, hash)) < 0){
		werrstr("block %s not in the arena", hashfmt(hash));
		return -1;
	}
	if((n = getblock(a, off, &t, h, data, &ns)) < 0 || memcmp(h, hash, Hashsize) != 0){
		werrstr("block %s damaged", hashfmt(hash));
		return -1;
	}
	if(t != type){
		werrstr("block %s: wrong type", hashfmt(hash));
		return -1;
	}
got:
	c = old;
	if(c->data == nil && (c->data = malloc(Blocksize)) == nil)
		return -1;
	memmove(c->hash, hash, Hashsize);
	memmove(c->data, data, n);
	c->type = type;
	c->n = n;
found:
	c->used = ++a->tick;
	if(c->n > max){
		werrstr("block %s too big", hashfmt(hash));
		return -1;
	}
	memmove(buf, c->data, c->n);
	return c->n;
}

int
arenaroot(Arena *a, uvlong off)
{
	uvlong *r;

	if((r = realloc(a->roots, (a->nroot+1) * sizeof *r)) == nil)
		return -1;
	a->roots = r;
	a->roots[a->nroot++] = off;
	return 0;
}

int
arenaaddroot(Arena *a, uchar *hash)
{
	vlong off;

	if(a->rfd >= 0)
		return rroot(a, hash);
	if((off = arenablock(a, hash)) < 0 || arenaroot(a, off) < 0)
		return -1;
	return arenasync(a);
}

/* the blocks on the disk, then the index saying where they end */
int
arenasync(Arena *a)
{
	if(a->rfd >= 0)
		return 0;	/* the far end syncs as it takes each root */
	if(fsync(a->fd) < 0 && !a->dev)
		return -1;	/* a partition says permission denied: its writes go straight to the disk */
	if(indexwriteroots(a) < 0 || indexwritehdr(a) < 0)
		return -1;
	fsync(a->ifd);
	return 0;
}

/* a reader's index read again if it's changed: 1 if it had, 0 if not, -1 */
int
arenarefresh(Arena *a)
{
	Dir d;

	if(dirstat(a->ifile, &d) < 0)
		return -1;
	if(d.qid.path == a->iqid.path && d.qid.vers == a->iqid.vers)
		return 0;
	if(indexload(a) < 0)
		return -1;
	return 1;
}
