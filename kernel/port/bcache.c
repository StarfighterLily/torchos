#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"		/* setlabel and up, for waserror */
#include "error.h"

/*
 * The block cache (docs/storage.md, "The block cache"): V6's buffer cache.
 * A Bdev is a file used as a disk (a partition of #S), cut into 4 KB
 * blocks. bread gives one, locked, read if it isn't cached; bget the same
 * without reading. The holder changes b->data and gives it back with
 * brelse (as it was), bdwrite (to be written later) or bwrite (written
 * now). The kflush process writes what bdwrite left every 5 seconds; bsync
 * writes a device's at once, waiting for blocks others hold.
 *
 * Each block is a page of its own, committed (page.c) as a program's
 * memory is, so a fault always finds a frame: when a commit would fail,
 * the cache gives back blocks nobody holds that aren't dirty, least
 * recently used first (bcachereclaim). A dirty block can't be given back
 * until it's written, so there are at most bdirtymax: past that bdwrite
 * writes at once, and bsync says if that failed. The Bufs themselves are the kernel's heap, out of the
 * floor kept back from the commit limit, so there are only so many that
 * they'd take about a quarter of it; past that, and when nothing more
 * can be committed, a new block takes the least recently used idle Buf.
 * A Buf whose read failed goes to the end of the list, the next to be
 * taken or given back; one whose write behind failed is kept, clean.
 *
 * What's been written may be in the device's own cache. bsync has the
 * file flushed, as a program's fsync would (a wstat that changes nothing):
 * so does the commit of a Hearth whose disk is a file in another Hearth,
 * or in a file server's tree. So what a bsync returned from has is on the
 * disk before anything written after it, which the journal rests on.
 *
 * A pinned block (bpin: a journal's metadata before its transaction
 * commits) is changed but not to be written: it isn't on the dirty list
 * or counted against bdirtymax, and isn't idle, until bdwrite or bwrite
 * gives it back. The file system bounds how many there are (its
 * transaction's size).
 *
 * bcachelock, a spin lock since commit asks for a reclaim holding a
 * segment's QLock, guards the hash, the lists, each Buf's ref and flags,
 * and the counts. A Buf's QLock is held by whoever bread gave it to; its
 * ref counts that holder and those waiting for it, and a Buf with refs is
 * never given back or used for another block. Flags change only with the
 * QLock held too, so a Buf is idle (could be given back) exactly while
 * its ref is 0 and it isn't dirty or pinned: hold and release keep nidle.
 *
 * kflush never waits for a Buf (it passes over one it can't have at
 * once), so a holder may sleep as long as it likes; bsync and bdevclose
 * do wait, which is why a holder mustn't call them. Whoever writes a
 * dirty block takes with it the dirty ones next to it on the disk that it
 * needn't wait for, up to Nbcluster in one transfer: a request costs a
 * disk about the same whatever its size.
 */

enum {
	Flushms	= 5000,
	Ndirtymax = 8192,	/* 32 MB, the most bdirtymax is made */
	Minhash	= 1024,
	Maxhash	= 1<<18,	/* 2 MB of chains */
};

static Lock bcachelock;
static Buf **hash;
static uint nhash;		/* a power of two */
static Buf lru = { .next = &lru, .prev = &lru };	/* lru.next is the most recently used */
static usize nbuf, nidle, ndirty, npinned, nbufmax;
static u64 dirtyseq;
static Bdev *bdevs;
usize bdirtymax;
int kflushoff;

static QLock flushlk;		/* kflush's pass over the devices; a device leaving them */
static Rendez flushr;
static int flushing;		/* kflush has been started */

static void	writeout(Buf*);

static uint
hashof(Bdev *d, uvlong no)
{
	return (uint)(((uintptr)d >> 6) + no) & (nhash - 1);
}

static Buf*
lookup(Bdev *d, uvlong no)
{
	Buf *b;

	for(b = hash[hashof(d, no)]; b != nil; b = b->hnext)
		if(b->dev == d && b->no == no)
			return b;
	return nil;
}

static void
hashadd(Buf *b)
{
	Buf **h;

	h = &hash[hashof(b->dev, b->no)];
	b->hnext = *h;
	*h = b;
}

static void
hashdel(Buf *b)
{
	Buf **l;

	for(l = &hash[hashof(b->dev, b->no)]; *l != nil; l = &(*l)->hnext)
		if(*l == b){
			*l = b->hnext;
			return;
		}
	panic("bcache: block %llu not in the hash", b->no);
}

static void
lrudel(Buf *b)
{
	b->prev->next = b->next;
	b->next->prev = b->prev;
}

static void
lrufront(Buf *b)
{
	b->next = lru.next;
	b->prev = &lru;
	lru.next->prev = b;
	lru.next = b;
}

static void
lruback(Buf *b)
{
	lrudel(b);
	b->prev = lru.prev;
	b->next = &lru;
	lru.prev->next = b;
	lru.prev = b;
}

static int
idle(Buf *b)
{
	return b->ref == 0 && (b->flags & (Bdirty|Bpinned)) == 0;
}

static void
hold(Buf *b)
{
	if(idle(b))
		nidle--;
	b->ref++;
	b->dev->nref++;
}

static void
release(Buf *b)
{
	if(b->ref == 0)
		panic("bcache: block %llu released and not held", b->no);
	b->ref--;
	b->dev->nref--;
	if(idle(b))
		nidle++;
}

/* b is held: it's to be written */
static void
setdirty(Buf *b)
{
	Bdev *d;

	if(b->flags & Bdirty)
		return;
	d = b->dev;
	b->flags |= Bdirty;
	b->dseq = ++dirtyseq;
	b->dnext = nil;
	b->dprev = d->dtail;
	if(d->dtail != nil)
		d->dtail->dnext = b;
	else
		d->dhead = b;
	d->dtail = b;
	d->ndirty++;
	ndirty++;
}

/* b is held: written, or never to be */
static void
setclean(Buf *b)
{
	Bdev *d;

	if((b->flags & Bdirty) == 0)
		return;
	d = b->dev;
	b->flags &= ~Bdirty;
	if(b->dprev != nil)
		b->dprev->dnext = b->dnext;
	else
		d->dhead = b->dnext;
	if(b->dnext != nil)
		b->dnext->dprev = b->dprev;
	else
		d->dtail = b->dprev;
	d->ndirty--;
	ndirty--;
}

/* b is held: may be written when it's dirty */
static void
unpin(Buf *b)
{
	if(b->flags & Bpinned){
		b->flags &= ~Bpinned;
		npinned--;
	}
}

/* b is held: its contents are nobody's now */
static void
setbad(Buf *b)
{
	setclean(b);
	unpin(b);
	b->flags &= ~Bvalid;
	b->checked = 0;
	lruback(b);
}

/*
 * How many Bufs and dirty blocks there may be, from the floor commit
 * keeps back (pages it never promises) and the limit; and the hash for
 * that many. Once, at the first bdevopen.
 */
static void
limits(void)
{
	usize limit, floor, max, dmax;
	Buf **h;
	uint n;

	if(hash != nil)
		return;
	committed(&limit);
	floor = pagestotal() - limit;
	max = floor * (Bsize/4) / sizeof(Buf);
	dmax = limit / 16;
	if(dmax > Ndirtymax)
		dmax = Ndirtymax;
	for(n = Minhash; n < Maxhash && n < max/4; n <<= 1)
		;
	if((h = malloc(n * sizeof *h)) == nil)
		error(Enomem);
	ilock(&bcachelock);
	if(hash == nil){
		nbufmax = max;
		if(bdirtymax == 0)
			bdirtymax = dmax;
		nhash = n;
		hash = h;
		h = nil;
	}
	iunlock(&bcachelock);
	free(h);
}

/* n blocks' contents, from block no, to or from the device in one transfer */
static void
bio(Bdev *d, uchar *data, uvlong no, int n, int write)
{
	Chan *c;
	long r;

	c = d->c;
	if(write){
		/* after it, so that a flush meanwhile doesn't count; and if it fails, part may be there */
		if(waserror()){
			d->unflushed = 1;
			nexterror();
		}
		r = devtab[c->type]->write(c, data, n*Bsize, no*Bsize);
		poperror();
		d->unflushed = 1;
	}else
		r = devtab[c->type]->read(c, data, n*Bsize, no*Bsize);
	if(r != n*Bsize)
		error(Eio);	/* the device is shorter than it said */
	ilock(&bcachelock);
	if(write)
		d->nwrite += n;
	else
		d->nread += n;
	d->nio++;
	iunlock(&bcachelock);
}

/* what's been written to d out of every cache under it, or error */
static void
devflush(Bdev *d)
{
	uchar null[STATFIXLEN];

	nullstat(null);
	qlock(&d->flk);		/* one that finds nothing to flush waits for who's flushing it */
	if(waserror()){
		d->unflushed = 1;
		qunlock(&d->flk);
		nexterror();
	}
	if(d->unflushed){
		d->unflushed = 0;	/* before: a write during the flush may not be in it */
		devtab[d->c->type]->wstat(d->c, null, sizeof null);
	}
	poperror();
	qunlock(&d->flk);
}

/* the least recently used idle Buf, taken from its block; with bcachelock held */
static Buf*
recycle(void)
{
	Buf *b;

	for(b = lru.prev; b != &lru; b = b->prev)
		if(idle(b)){
			hashdel(b);
			return b;
		}
	return nil;
}

/* a Buf with a page, its ref the caller's, its page committed already: nil, and not committed, if there's no memory */
static Buf*
newbuf(void)
{
	Buf *b;
	Page *pg;

	b = malloc(sizeof *b);
	pg = pagealloc(0, Oblock);
	if(b == nil || pg == nil){
		free(b);
		pagefree(pg);
		uncommit(1);
		return nil;
	}
	b->page = pg;
	b->data = pageva(pg);
	return b;
}

/* b, nobody's and in no list, is block no's, and held: with bcachelock held */
static void
install(Buf *b, Bdev *d, uvlong no)
{
	b->dev = d;
	b->no = no;
	b->flags = 0;
	b->checked = 0;
	b->ref = 0;
	hold(b);
	hashadd(b);
	lrufront(b);
}

static void
freebuf(Buf *b)
{
	pagefree(b->page);
	free(b);
}

/*
 * A Buf for the block: the one it has, or a new one while the cache may
 * grow, or the least recently used idle one. If none is idle, the image
 * cache may still give a frame for a new one.
 */
Buf*
bget(Bdev *d, uvlong no)
{
	Buf *b, *nb;
	int grow, full;

	if(no >= d->nblock)
		error(Eblock);
	nb = nil;
	for(;;){
		grow = full = 0;
		ilock(&bcachelock);
		if(d->closing){
			iunlock(&bcachelock);
			b = nil;
			break;
		}
		if((b = lookup(d, no)) != nil){
			hold(b);
			lrudel(b);
			lrufront(b);
			iunlock(&bcachelock);
			break;
		}
		if(nb != nil){
			b = nb;
			nb = nil;
			nbuf++;
			nidle++;	/* until hold, below */
		}else{
			full = nbuf >= nbufmax;
			grow = !full && commitfree(1) == 0;
			if(!grow && (b = recycle()) != nil)
				lrudel(b);
		}
		if(b != nil){
			install(b, d, no);
			iunlock(&bcachelock);
			break;
		}
		iunlock(&bcachelock);
		if((!grow && (full || commit(1) < 0)) || (nb = newbuf()) == nil)
			error(Enomem);
		/* and look again: another process may have read the block meanwhile */
	}
	if(nb != nil){
		freebuf(nb);
		uncommit(1);
	}
	if(b == nil)
		error(Ehungup);		/* the device is being closed */
	qlock(&b->lk);
	return b;
}

Buf*
bread(Bdev *d, uvlong no)
{
	Buf *b;

	b = bget(d, no);
	if(b->flags & Bvalid)
		return b;
	if(waserror()){
		ilock(&bcachelock);
		lruback(b);
		iunlock(&bcachelock);
		brelse(b);
		nexterror();
	}
	bio(d, b->data, no, 1, 0);
	poperror();
	ilock(&bcachelock);
	b->flags |= Bvalid;
	iunlock(&bcachelock);
	return b;
}

/*
 * A Buf for a block that has none, locked: nil if it has one, or if a new
 * one would take more than memory nobody wants and the cache's own.
 */
static Buf*
bnew(Bdev *d, uvlong no)
{
	Buf *b, *nb;

	nb = nil;
	b = nil;
	ilock(&bcachelock);
	if(d->closing || lookup(d, no) != nil)
		goto out;
	if(nbuf < nbufmax && commitfree(1) == 0){
		iunlock(&bcachelock);
		if((nb = newbuf()) == nil)
			return nil;
		ilock(&bcachelock);
		if(d->closing || lookup(d, no) != nil)
			goto out;	/* another process got in meanwhile */
		b = nb;
		nb = nil;
		nbuf++;
		nidle++;	/* until hold */
	}else if((b = recycle()) != nil)
		lrudel(b);
	if(b != nil){
		install(b, d, no);
		if(!canqlock(&b->lk))
			panic("bcache: a new block locked");
	}
out:
	iunlock(&bcachelock);
	if(nb != nil){
		freebuf(nb);
		uncommit(1);
	}
	return b;
}

/* 1, or 0 if it can't be read */
static int
tryread(Bdev *d, uchar *data, uvlong no, int n)
{
	if(waserror())
		return 0;
	bio(d, data, no, n, 0);
	poperror();
	return 1;
}

/* v's n blocks, next to each other, locked and not valid, read: those that can't be are left so */
static void
readrun(Buf **v, int n)
{
	uchar *run;
	int i, ok;

	run = n > 1 ? malloc(n*Bsize) : nil;
	ok = run != nil && tryread(v[0]->dev, run, v[0]->no, n);
	for(i = 0; i < n; i++){
		if(ok)
			memmove(v[i]->data, run + i*Bsize, Bsize);
		else if(run == nil)	/* one, or no memory */
			ok = tryread(v[i]->dev, v[i]->data, v[i]->no, 1);
		ilock(&bcachelock);
		if(ok)
			v[i]->flags |= Bvalid;
		else
			lruback(v[i]);
		iunlock(&bcachelock);
		brelse(v[i]);
		if(run == nil)
			ok = 0;
	}
	free(run);
}

/*
 * The n blocks from no will be wanted: those not in the cache are read,
 * as many at once as are next to each other. A read that fails is for the
 * bread that wants the block to find out.
 */
void
bahead(Bdev *d, uvlong no, int n)
{
	Buf *v[Nbcluster], *b;
	int k;

	k = 0;
	for(; n > 0 && no < d->nblock; n--, no++){
		b = bnew(d, no);
		if(b != nil)
			v[k++] = b;
		if(k > 0 && (b == nil || k == Nbcluster)){
			readrun(v, k);
			k = 0;
		}
	}
	if(k > 0)
		readrun(v, k);
}

void
brelse(Buf *b)
{
	qunlock(&b->lk);
	ilock(&bcachelock);
	release(b);
	iunlock(&bcachelock);
}

void
bdwrite(Buf *b)
{
	int full;

	ilock(&bcachelock);
	unpin(b);
	full = (b->flags & Bdirty) == 0 && ndirty >= bdirtymax;
	b->flags |= Bvalid;
	setdirty(b);
	iunlock(&bcachelock);
	if(full)
		writeout(b);	/* now, and the dirty ones next to it, making room for more */
	else
		brelse(b);
}

void
bwrite(Buf *b)
{
	if(waserror()){
		/* the disk has who knows what, and this wasn't written: neither is the block now */
		ilock(&bcachelock);
		setbad(b);
		iunlock(&bcachelock);
		brelse(b);
		nexterror();
	}
	bio(b->dev, b->data, b->no, 1, 1);
	poperror();
	ilock(&bcachelock);
	setclean(b);
	unpin(b);
	b->flags |= Bvalid;
	iunlock(&bcachelock);
	brelse(b);
}

/*
 * Changed, but not to be written until it's given back by bdwrite or
 * bwrite: off the dirty list if it was on it (what it had then isn't to
 * be written either), so kflush, bsync and the dirty limit never see it.
 * Not idle, so never given back.
 */
void
bpin(Buf *b)
{
	ilock(&bcachelock);
	setclean(b);
	if((b->flags & Bpinned) == 0){
		b->flags |= Bpinned;
		npinned++;
	}
	b->flags |= Bvalid;
	iunlock(&bcachelock);
	brelse(b);
}

/* Forgotten: the next bread reads the disk. */
void
bdiscard(Buf *b)
{
	ilock(&bcachelock);
	setbad(b);
	iunlock(&bcachelock);
	brelse(b);
}

/*
 * A dirty block written behind, held and locked: a write that fails is
 * kept against its device for bsync to report, and the block made clean
 * (not retried) but kept, with what it holds.
 */
static void
writeone(Buf *b)
{
	Bdev *d;

	d = b->dev;
	if(waserror()){
		print("torch: bcache: block %llu: %s\n", b->no, up->errstr);
		ilock(&bcachelock);
		if(d->nerr++ == 0)
			kstrcpy(d->err, up->errstr, sizeof d->err);
		/*
		 * Not tried again, but what it holds is still the newest
		 * there is: a read finds it, not the disk's older copy
		 * (a journal's committed block, whose home write failed).
		 * It stays where it is in the list, so it's given back no
		 * sooner than any other block; once it is, a read gets the
		 * disk's, but bsync has said by then that the device failed.
		 */
		setclean(b);
		iunlock(&bcachelock);
		return;
	}
	bio(d, b->data, b->no, 1, 1);
	poperror();
	ilock(&bcachelock);
	setclean(b);
	iunlock(&bcachelock);
}

/* v's n blocks, next to each other, in one transfer; or if that fails, each alone, to find which it is */
static void
writerun(Buf **v, int n)
{
	uchar *volatile run;
	int i;

	run = n > 1 ? malloc(n*Bsize) : nil;
	if(run != nil){
		for(i = 0; i < n; i++)
			memmove(run + i*Bsize, v[i]->data, Bsize);
		if(!waserror()){
			bio(v[0]->dev, run, v[0]->no, n, 1);
			poperror();
			free(run);
			ilock(&bcachelock);
			for(i = 0; i < n; i++)
				setclean(v[i]);
			iunlock(&bcachelock);
			return;
		}
		free(run);
	}
	for(i = 0; i < n; i++)
		writeone(v[i]);
}

/*
 * A dirty block to be written with b, locked: block no if it's dirty too
 * and can be had without waiting. With bcachelock held.
 */
static Buf*
companion(Bdev *d, uvlong no)
{
	Buf *b;

	b = lookup(d, no);
	if(b == nil || (b->flags & Bdirty) == 0 || !canqlock(&b->lk))
		return nil;
	hold(b);
	return b;
}

/* the dirty block b, held and locked, written with those next to it, and all let go */
static void
writeout(Buf *b)
{
	Buf *v[2*Nbcluster], *x;
	int lo, hi;

	lo = hi = Nbcluster;	/* v[lo..hi), b in the middle */
	v[hi++] = b;
	ilock(&bcachelock);
	while(hi - lo < Nbcluster && b->no >= (uvlong)(Nbcluster - lo + 1) &&
	      (x = companion(b->dev, b->no - (Nbcluster - lo + 1))) != nil)
		v[--lo] = x;
	while(hi - lo < Nbcluster && (x = companion(b->dev, b->no + (hi - Nbcluster))) != nil)
		v[hi++] = x;
	iunlock(&bcachelock);
	writerun(v + lo, hi - lo);
	while(lo < hi)
		brelse(v[lo++]);
}

/*
 * d's dirty blocks, oldest first, those that were when it began (those
 * dirtied meanwhile can wait, but may go with one next to them). If wait,
 * every one, waiting for those others hold; else those nobody holds.
 */
static void
writedirty(Bdev *d, int wait)
{
	Buf *b;
	u64 last;

	ilock(&bcachelock);
	last = dirtyseq;
	iunlock(&bcachelock);
	for(;;){
		ilock(&bcachelock);
		for(b = d->dhead; b != nil && !wait && b->ref != 0; b = b->dnext)
			;
		if(b == nil || b->dseq > last){
			iunlock(&bcachelock);
			return;
		}
		hold(b);
		iunlock(&bcachelock);
		if(wait)
			qlock(&b->lk);
		else if(!canqlock(&b->lk)){
			/* another took it between our look and ours: it's theirs, and held, so passed over now */
			ilock(&bcachelock);
			release(b);
			iunlock(&bcachelock);
			continue;
		}
		if(b->flags & Bdirty)
			writeout(b);
		else
			brelse(b);
	}
}

static void
kflush(void *arg)
{
	Bdev *d;

	USED(arg);
	for(;;){
		tsleepkeep(&flushr, return0, nil, Flushms);
		if(kflushoff)
			continue;
		/* devices are added at the head and leave only with flushlk held */
		qlock(&flushlk);
		for(d = bdevs; d != nil; d = d->next)
			writedirty(d, 0);
		qunlock(&flushlk);
	}
}

/* d's failed writes, once: error if there were any */
static void
writeerr(Bdev *d)
{
	char err[ERRMAX];
	int n;

	ilock(&bcachelock);
	n = d->nerr;
	d->nerr = 0;
	kstrcpy(err, d->err, sizeof err);
	iunlock(&bcachelock);
	if(n > 0)
		error(err);
}

void
bsync(Bdev *d)
{
	writedirty(d, 1);
	writeerr(d);
	devflush(d);
}

Bdev*
bdevopen(Chan *c)
{
	Bdev *d;
	vlong len;
	int start;

	len = chanlen(c);
	limits();
	ilock(&bcachelock);
	start = !flushing;
	flushing = 1;
	iunlock(&bcachelock);
	if(start && kproc("kflush", kflush, nil) == nil){
		flushing = 0;
		error(Enomem);
	}
	if((d = malloc(sizeof *d)) == nil)
		error(Enomem);
	incref(&c->ref);
	d->c = c;
	d->nblock = len / Bsize;
	ilock(&bcachelock);
	d->next = bdevs;
	bdevs = d;
	iunlock(&bcachelock);
	return d;
}

void
bdevclose(Bdev *d)
{
	Buf *b, *next, *gone;
	Bdev **l;
	usize n;

	ilock(&bcachelock);
	if(d->closing || d->nref != 0){
		iunlock(&bcachelock);
		error(Einuse);
	}
	d->closing = 1;
	iunlock(&bcachelock);
	writedirty(d, 1);

	/* kflush may be writing one of d's blocks: once it's done, d is out of its list */
	gone = nil;
	n = 0;
	qlock(&flushlk);
	ilock(&bcachelock);
	if(d->nref != 0)
		panic("bcache: a block held while its device was closed");
	for(l = &bdevs; *l != nil; l = &(*l)->next)
		if(*l == d){
			*l = d->next;
			break;
		}
	for(b = lru.next; b != &lru; b = next){
		next = b->next;
		if(b->dev != d)
			continue;
		if(idle(b))
			nidle--;
		setclean(b);	/* only if dirtied after writedirty began: lost */
		unpin(b);	/* never to be written: its journal didn't commit it */
		hashdel(b);
		lrudel(b);
		nbuf--;
		b->hnext = gone;
		gone = b;
		n++;
	}
	iunlock(&bcachelock);
	qunlock(&flushlk);
	for(; gone != nil; gone = next){
		next = gone->hnext;
		freebuf(gone);
	}
	uncommit(n);
	if(waserror()){
		cclose(d->c);
		free(d);
		nexterror();
	}
	writeerr(d);
	devflush(d);
	poperror();
	cclose(d->c);
	free(d);
}

usize
bcachereclaim(usize n)
{
	Buf *b, *prev, *gone;
	usize k;

	gone = nil;
	k = 0;
	ilock(&bcachelock);
	for(b = lru.prev; b != &lru && k < n; b = prev){
		prev = b->prev;
		if(!idle(b))
			continue;
		hashdel(b);
		lrudel(b);
		nidle--;
		nbuf--;
		b->hnext = gone;
		gone = b;
		k++;
	}
	iunlock(&bcachelock);
	for(; gone != nil; gone = b){
		b = gone->hnext;
		freebuf(gone);
	}
	if(k > 0)
		uncommit(k);
	return k;
}

usize
bcachestat(usize *nb, usize *nd)
{
	usize n;

	ilock(&bcachelock);
	*nb = nbuf;
	*nd = ndirty + npinned;
	n = nidle;
	iunlock(&bcachelock);
	return n;
}
