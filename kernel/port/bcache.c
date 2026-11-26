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
 * writes at once. The Bufs themselves are the kernel's heap, out of the
 * floor kept back from the commit limit, so there are only so many that
 * they'd take about a quarter of it; past that, and when nothing more
 * can be committed, a new block takes the least recently used idle Buf.
 * A Buf whose read or write failed goes to the end of the list, the next
 * to be taken or given back.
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
 * do wait, which is why a holder mustn't call them.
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
static Bdev *bdevs;
usize bdirtymax;
int kflushoff;

static QLock flushlk;		/* kflush's pass over the devices; a device leaving them */
static Rendez flushr;
static int flushing;		/* kflush has been started */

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

/* the block's contents to or from the device */
static void
bio(Buf *b, int write)
{
	Chan *c;
	long n;

	c = b->dev->c;
	if(write)
		n = devtab[c->type]->write(c, b->data, Bsize, b->no * Bsize);
	else
		n = devtab[c->type]->read(c, b->data, Bsize, b->no * Bsize);
	if(n != Bsize)
		error(Eio);	/* the device is shorter than it said */
	ilock(&bcachelock);
	if(write)
		b->dev->nwrite++;
	else
		b->dev->nread++;
	iunlock(&bcachelock);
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

/* a Buf with a page, its ref the caller's; its page committed already */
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
		error(Enomem);
	}
	b->page = pg;
	b->data = pageva(pg);
	return b;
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
			b->dev = d;
			b->no = no;
			b->flags = 0;
			b->checked = 0;
			b->ref = 0;
			hold(b);
			hashadd(b);
			lrufront(b);
			iunlock(&bcachelock);
			break;
		}
		iunlock(&bcachelock);
		if(!grow && (full || commit(1) < 0))
			error(Enomem);
		nb = newbuf();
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
	bio(b, 0);
	poperror();
	ilock(&bcachelock);
	b->flags |= Bvalid;
	iunlock(&bcachelock);
	return b;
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
	ilock(&bcachelock);
	unpin(b);
	if((b->flags & Bdirty) == 0 && ndirty >= bdirtymax){
		iunlock(&bcachelock);
		bwrite(b);
		return;
	}
	b->flags |= Bvalid;
	setdirty(b);
	iunlock(&bcachelock);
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
	bio(b, 1);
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
 * kept against its device for bsync to report, and the block forgotten.
 */
static void
writeout(Buf *b)
{
	Bdev *d;

	d = b->dev;
	if(waserror()){
		print("torch: bcache: block %llu: %s\n", b->no, up->errstr);
		ilock(&bcachelock);
		if(d->nerr++ == 0)
			kstrcpy(d->err, up->errstr, sizeof d->err);
		setbad(b);
		iunlock(&bcachelock);
		return;
	}
	bio(b, 1);
	poperror();
	ilock(&bcachelock);
	setclean(b);
	iunlock(&bcachelock);
}

/*
 * d's dirty blocks, oldest first, as many as there were when it began
 * (those dirtied meanwhile can wait). If wait, every one, waiting for
 * those others hold; else those nobody holds.
 */
static void
writedirty(Bdev *d, int wait)
{
	Buf *b;
	usize n;

	ilock(&bcachelock);
	n = d->ndirty;
	iunlock(&bcachelock);
	while(n-- > 0){
		ilock(&bcachelock);
		for(b = d->dhead; b != nil && !wait && b->ref != 0; b = b->dnext)
			;
		if(b == nil){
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
	cclose(d->c);
	if(waserror()){
		free(d);
		nexterror();
	}
	writeerr(d);
	poperror();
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
