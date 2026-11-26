/*
 * journal.c: Hearth's metadata journal (docs/storage.md, "Crash safety:
 * the journal").
 *
 * A changed metadata block is pinned in the cache (bpin) and its number
 * kept in the running transaction; nothing pinned reaches its home. A
 * commit writes a descriptor (the home numbers) and a copy of each block
 * into the journal, then syncs: file data goes home here too, before the
 * commit that points at it (ordered). Then the commit block, holding a
 * CRC32C of everything before it, and a second sync: the transaction is
 * on the disk once that block is. Only then are the blocks unpinned, to
 * be written home by the cache when it likes. A checkpoint, when half
 * the journal has been used, syncs everything home and moves the
 * superblock's replay point up to the end of the log.
 *
 * Freed blocks are not to be had again until the transaction that freed
 * them commits (or a crash could leave a file of the last commit with
 * another's data in it), and a freed block that's in the journal not
 * until a checkpoint (or replaying its old copy could write over the
 * file that has it now: the problem ext3's revoke records solve). The
 * bitmap says free at once, in the same transaction as the change that
 * freed them, so a crash doesn't leak them (but a file removed while
 * open is freed at its last reference, and a crash before that leaks it:
 * there's no orphan list yet); the two lists here say which
 * free blocks hballoc must pass over. An operation that finds no room
 * while blocks are waiting commits and tries again (htxretry), as ext4
 * does.
 */
#include "hearthsys.h"
#include "hearth.h"

static char Ebigtx[] = "hearth: transaction too large for the journal";

/* Sets of block numbers. */
static void
setinit(Hset *s, u64 most)
{
	u32 cap;

	for(cap = 64; cap < 2*most; cap <<= 1)
		;
	s->v = malloc(cap * sizeof s->v[0]);
	if(s->v == nil)
		error(Enomem);
	memset(s->v, 0, cap * sizeof s->v[0]);
	s->cap = cap;
	s->n = 0;
}

static u32
slot(Hset *s, u64 no)
{
	u32 i;

	i = (u32)(no * 0x9E3779B97F4A7C15ULL >> 40) & (s->cap - 1);
	while(s->v[i] != 0 && s->v[i] != no)
		i = (i+1) & (s->cap - 1);
	return i;
}

static int
setin(Hset *s, u64 no)
{
	return s->v[slot(s, no)] == no;
}

/* 1 if it's new; the caller has made sure there's room. */
static int
setadd(Hset *s, u64 no)
{
	u32 i;

	i = slot(s, no);
	if(s->v[i] == no)
		return 0;
	s->v[i] = no;
	s->n++;
	return 1;
}

static void
setclear(Hset *s)
{
	if(s->n > 0)
		memset(s->v, 0, s->cap * sizeof s->v[0]);
	s->n = 0;
}

/* The journal's block at position pos, which runs on past its end. */
static u64
jblk(Hfs *fs, u64 pos)
{
	return fs->sb.jstart + pos % fs->sb.jlen;
}

/* A transaction of n blocks in the journal: descriptors and a commit. */
static u64
txsize(u64 n)
{
	return n + (n + Hjper - 1) / Hjper + 1;
}

/* The superblock replay copied home: it must be this file system's. */
static void
resuper(Hfs *fs)
{
	Hsuper s;
	Buf *b;
	int ok;

	b = bread(fs->dev, 1);
	ok = hsealed(b->data, 1, Ksuper) && hsuperunpack(&s, b->data) == 0;
	brelse(b);
	if(!ok || memcmp(s.uuid, fs->sb.uuid, 16) != 0 || s.nblock != fs->sb.nblock ||
	   s.jstart != fs->sb.jstart || s.jlen != fs->sb.jlen)
		hbad(fs, 1);
	fs->sb = s;
}

/*
 * The journal's state from the superblock; if it wasn't unmounted
 * cleanly, what committed since the last checkpoint replayed, and the
 * superblock (in memory: the mount writes it) saying replay starts
 * after it.
 */
void
hjopen(Hfs *fs)
{
	u64 end, seq, n;

	setinit(&fs->tx, fs->sb.jlen);
	setinit(&fs->logged, fs->sb.jlen);
	fs->txv = malloc(fs->sb.jlen * sizeof fs->txv[0]);
	if(fs->txv == nil)
		error(Enomem);
	fs->jhead = fs->sb.jreplay - fs->sb.jstart;
	fs->seq = fs->sb.jseq;
	fs->txmax = fs->sb.jlen / 4;
	if(fs->sb.flags & Sclean)
		return;
	n = hjscan(fs, 0, &end, &seq);
	if(n > 0){
		if(fs->rdonly)
			error("hearth: the journal must be replayed: mount it writable");
		hjscan(fs, 1, &end, &seq);
		fs->nreplayed = n;
		resuper(fs);
	}
	fs->jhead = end % fs->sb.jlen;
	fs->seq = seq;
	fs->sb.jreplay = jblk(fs, fs->jhead);
	fs->sb.jseq = seq;
}

void
hjclose(Hfs *fs)
{
	free(fs->tx.v);
	free(fs->logged.v);
	free(fs->txv);
	free(fs->freed);
	free(fs->held);
	fs->tx.v = fs->logged.v = fs->txv = nil;
	fs->freed = fs->held = nil;
}

/*
 * Into the running transaction, and given back pinned. A transaction
 * the journal can't hold breaks the file system: one operation would
 * have to change a quarter of the journal's worth of metadata.
 */
void
hjpin(Hfs *fs, Buf *b)
{
	if(!setin(&fs->tx, b->no)){
		if(fs->jused + txsize(fs->tx.n + 1) >= fs->sb.jlen){
			/* never written, and not in the transaction for hjdiscard to find: forgotten now */
			bdiscard(b);
			fs->broken = 1;
			error(Ebigtx);
		}
		setadd(&fs->tx, b->no);
		fs->txv[fs->tx.n - 1] = b->no;
	}
	bpin(b);
}

/* After a change that failed: what it changed is never written. */
void
hjdiscard(Hfs *fs)
{
	u32 i;

	for(i = 0; i < fs->tx.n; i++)
		bdiscard(bread(fs->dev, fs->txv[i]));
	setclear(&fs->tx);
	fs->sbdirty = 0;
}

static void
jheader(Hfs *fs, uchar *p, u32 n)
{
	hp64(p, fs->seq);
	memmove(p+8, fs->sb.uuid, 16);
	hp32(p+24, n);
}

/*
 * The running transaction to the journal, and committed. If any of it
 * fails, the file system is broken: its blocks are still pinned, never
 * to be written, and a mount replays what had committed.
 */
void
hcommit(Hfs *fs)
{
	Buf *d, *h, *j;
	u64 pos, n, k, i, x;
	u32 crc;

	if(fs->rdonly)
		return;
	hwritable(fs);
	if(fs->ntx != 0)
		error("hearth: commit inside an operation");
	if(waserror()){
		fs->broken = 1;
		nexterror();
	}
	if(fs->sbdirty)
		hsuperpin(fs);
	n = fs->tx.n;
	if(n == 0){
		bsync(fs->dev);		/* data only: nothing points anywhere new */
		poperror();
		return;
	}
	pos = fs->jhead;
	crc = 0;
	for(i = 0; i < n; i += k){
		k = n - i < Hjper ? n - i : Hjper;
		d = bget(fs->dev, jblk(fs, pos));
		memset(d->data, 0, Hbsize);
		jheader(fs, d->data, k);
		for(x = 0; x < k; x++)
			hp64(d->data + Hjhdr + x*8, fs->txv[i+x]);
		hseal(d->data, d->no, Kjdesc);
		d->checked = 0;
		crc = crc32c(crc, d->data, Hbsize);
		bdwrite(d);
		pos++;
		for(x = 0; x < k; x++){
			h = bread(fs->dev, fs->txv[i+x]);	/* pinned: cached */
			j = bget(fs->dev, jblk(fs, pos));
			memmove(j->data, h->data, Hbsize);
			j->checked = 0;
			crc = crc32c(crc, j->data, Hbsize);
			bdwrite(j);
			brelse(h);
			pos++;
		}
	}
	bsync(fs->dev);		/* the copies, and the data they point at */
	d = bget(fs->dev, jblk(fs, pos));
	memset(d->data, 0, Hbsize);
	jheader(fs, d->data, n);
	hp32(d->data+28, crc);
	hp64(d->data+32, nsec());
	hseal(d->data, d->no, Kjcommit);
	d->checked = 0;
	bdwrite(d);
	bsync(fs->dev);		/* committed */
	pos++;
	for(i = 0; i < n; i++){
		bdwrite(bread(fs->dev, fs->txv[i]));
		setadd(&fs->logged, fs->txv[i]);
	}
	fs->jused += pos - fs->jhead;
	fs->jhead = pos % fs->sb.jlen;
	fs->seq++;
	setclear(&fs->tx);
	for(i = 0; i < (u64)fs->nfreed; i++)
		fs->nexcl -= fs->freed[i].len;
	fs->nfreed = 0;
	fs->ncommit++;
	poperror();
	if(fs->jused > fs->sb.jlen / 2)
		hcheckpoint(fs);
}

/*
 * With nothing pinned (just after a commit): everything home, then the
 * superblock saying replay starts where the next transaction will go.
 */
void
hcheckpoint(Hfs *fs)
{
	u64 i;

	if(fs->tx.n != 0 || fs->sbdirty)
		error("hearth: checkpoint with a transaction running");
	if(waserror()){
		fs->broken = 1;
		nexterror();
	}
	bsync(fs->dev);
	fs->sb.jreplay = jblk(fs, fs->jhead);
	fs->sb.jseq = fs->seq;
	hsuperput(fs);
	bsync(fs->dev);
	poperror();
	fs->jused = 0;
	setclear(&fs->logged);
	for(i = 0; i < (u64)fs->nheld; i++)
		fs->nexcl -= fs->held[i].len;
	fs->nheld = 0;
	fs->ncheckpoint++;
}

static void
addrun(Hrun **v, int *n, int *max, u64 no)
{
	Hrun *r;
	int want;

	if(*n > 0 && (*v)[*n-1].start + (*v)[*n-1].len == no){
		(*v)[*n-1].len++;
		return;
	}
	if(*n == *max){
		want = *max ? *max*2 : 16;
		r = malloc(want * sizeof *r);
		if(r == nil)
			error(Enomem);
		memmove(r, *v, *n * sizeof *r);
		free(*v);
		*v = r;
		*max = want;
	}
	(*v)[*n].start = no;
	(*v)[*n].len = 1;
	(*n)++;
}

void
hjfreed(Hfs *fs, u64 no, u64 n)
{
	u64 b;

	for(b = no; b < no+n; b++){
		if(setin(&fs->logged, b) || setin(&fs->tx, b))
			addrun(&fs->held, &fs->nheld, &fs->maxheld, b);
		else
			addrun(&fs->freed, &fs->nfreed, &fs->maxfreed, b);
		fs->nexcl++;
	}
}

static u32
avail(Hrun *v, int nv, u64 no, u32 n, u64 *skip)
{
	int i;

	for(i = 0; i < nv; i++){
		if(v[i].start + v[i].len <= no || v[i].start >= no + n)
			continue;
		if(v[i].start <= no){
			*skip = v[i].start + v[i].len;
			return 0;
		}
		n = v[i].start - no;
	}
	return n;
}

u32
hjavail(Hfs *fs, u64 no, u32 n, u64 *skip)
{
	n = avail(fs->freed, fs->nfreed, no, n, skip);
	if(n > 0)
		n = avail(fs->held, fs->nheld, no, n, skip);
	return n;
}

/*
 * An operation found no room, having changed nothing: if blocks are
 * waiting for a commit or a checkpoint, have them, once.
 */
int
htxretry(Hfs *fs)
{
	if(fs->ntx != 0 || fs->rdonly || fs->broken || fs->nexcl == 0 || strcmp(herrstr(), Efull) != 0)
		return 0;
	hcommit(fs);
	if(fs->nheld > 0)
		hcheckpoint(fs);
	return 1;
}

/* Is it this file system's block of transaction seq, of that kind? */
static int
jblock(Hfs *fs, uchar *p, u64 no, int kind, u64 seq)
{
	return hsealed(p, no, kind) && hg64(p) == seq && memcmp(p+8, fs->sb.uuid, 16) == 0;
}

/*
 * One transaction from pos: its blocks (with descriptors and commit), or
 * 0 if there isn't a whole one there. If replay, copied home.
 */
static u64
jtx(Hfs *fs, u64 pos, u64 seq, int replay)
{
	Buf *b, *c, *h;
	u64 at, home, total, i, k;
	u32 crc;

	crc = 0;
	total = 0;
	for(at = pos; at - pos < fs->sb.jlen; ){
		b = bread(fs->dev, jblk(fs, at));
		if(jblock(fs, b->data, b->no, Kjcommit, seq)){
			k = hg32(b->data+24) == total && hg32(b->data+28) == crc && total > 0;
			brelse(b);
			return k ? at + 1 - pos : 0;
		}
		if(!jblock(fs, b->data, b->no, Kjdesc, seq)){
			brelse(b);
			return 0;
		}
		k = hg32(b->data+24);
		if(k == 0 || k > Hjper || at + 1 + k - pos >= fs->sb.jlen){
			brelse(b);
			return 0;
		}
		crc = crc32c(crc, b->data, Hbsize);
		for(i = 0; i < k; i++){
			home = hg64(b->data + Hjhdr + i*8);
			if(home != 1 && (home < fs->dstart || home >= fs->sb.nblock - 1)){
				brelse(b);
				hbad(fs, jblk(fs, at));
			}
			c = bread(fs->dev, jblk(fs, at + 1 + i));
			crc = crc32c(crc, c->data, Hbsize);
			if(replay){
				h = bget(fs->dev, home);
				memmove(h->data, c->data, Hbsize);
				h->checked = 0;
				bdwrite(h);
			}
			brelse(c);
		}
		brelse(b);
		total += k;
		at += 1 + k;
	}
	return 0;
}

/*
 * The whole transactions from the superblock's replay point: how many,
 * and the position and sequence number after them. Replaying, each is
 * found whole before any of it is copied home, then the copies are
 * synced: replay again after a crash during this one does the same.
 */
u64
hjscan(Hfs *fs, int replay, u64 *end, u64 *endseq)
{
	u64 pos, seq, n, len;

	pos = fs->sb.jreplay - fs->sb.jstart;
	seq = fs->sb.jseq;
	for(n = 0; ; n++, seq++, pos += len){
		len = jtx(fs, pos, seq, 0);
		if(len == 0 || pos + len - (fs->sb.jreplay - fs->sb.jstart) >= fs->sb.jlen)
			break;
		if(replay)
			jtx(fs, pos, seq, 1);
	}
	if(replay && n > 0)
		bsync(fs->dev);
	*end = pos;
	*endseq = seq;
	return n;
}
