#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #M, the mount driver (docs/files.md, "File servers"): a 9P2000 client.
 * Each operation on a file in a mounted tree is a request to the server on
 * the other end of the connection, matched to its reply by tag, so many
 * are outstanding at once and a slow one holds up nothing else.
 *
 * A connection (Mnt) is the open file mount was given: a pipe, a post in
 * #s. Mounting the same open file again uses the same connection, with an
 * attach of its own. The connection is closed when the last Chan in its
 * trees goes, which for a pipe nobody else holds tells the server so.
 *
 * Nothing reads the connection but the processes waiting on it (Plan 9's
 * way, without a kernel process): the first to wait takes the reader's
 * part (Mnt.rip), reads replies and hands each to its waiter, until its
 * own comes; then another waiter takes over. A reply read in part when the
 * reader is interrupted stays in Mnt.rbuf for the next.
 *
 * An interrupted request is flushed (Tflush), and the process waits for
 * the server to answer the flush; if the reply to the request comes first,
 * the request succeeded after all. A process interrupted again, or killed,
 * leaves the two requests behind (abandoned), and they are freed as their
 * replies come, so a tag is never used again while the server may answer it.
 * Tversion alone isn't flushed: it has no tag to flush by, and one who may
 * not be a server at all needn't answer anything: the connection is given up.
 */

enum {
	Tversion = 100, Rversion,
	Tauth = 102, Rauth,
	Tattach = 104, Rattach,
	Rerror = 107,
	Tflush = 108, Rflush,
	Twalk = 110, Rwalk,
	Topen = 112, Ropen,
	Tcreate = 114, Rcreate,
	Tread = 116, Rread,
	Twrite = 118, Rwrite,
	Tclunk = 120, Rclunk,
	Tremove = 122, Rremove,
	Tstat = 124, Rstat,
	Twstat = 126, Rwstat,

	NOTAG	= 0xFFFF,
	Hdrsz	= 7,		/* size[4] type[1] tag[2] */
	Qidsz	= 13,
	IOHDRSZ	= 24,		/* a Twrite's or Rread's header, rounded up: what msize must leave for it */
	Msize	= 8192 + IOHDRSZ,	/* the most the kernel asks for */
	Minmsize = 512,		/* room for the largest walk, attach or create of one name the kernel sends */
	BIT16SZ	= 2,
	Maxrpc	= 1024,		/* requests outstanding on a connection, abandoned ones too (docs/kernel.md, "Limits") */
	Maxdepth = 4,		/* a connection that is a file in a tree mounted from one that... */
};

#define NOFID	0xFFFFFFFFU	/* above INT_MAX, so not in the enum */

typedef struct Mnt Mnt;
typedef struct Mntrpc Mntrpc;

/* a request and, once it comes, its reply */
struct Mntrpc {
	Mntrpc	*next;		/* in Mnt.rpcs */
	Mnt	*mt;
	u16	tag;
	int	sent;		/* written, or being written: a reply may come */
	int	done;		/* the reply is in rbuf */
	int	gone;		/* no reply will come: its flush was answered */
	int	abandoned;	/* nobody waits: freed when its reply, or its flush's, comes */
	Mntrpc	*flushed;	/* a Tflush's: the request it flushes */
	Rendez	r;
	uchar	*tbuf;
	u32	tlen;
	uchar	*rbuf;		/* msize bytes */
	u32	rlen;
};

/* a connection to a server */
struct Mnt {
	Ref	ref;		/* the Chans in its trees, and anyone setting one up */
	Mnt	*next;		/* in mnts */
	Chan	*c;		/* the connection */
	u32	id;		/* its trees' Chan.dev */
	u32	msize;
	QLock	vq;		/* held by its maker until the version is agreed */
	int	ok;		/* it was */
	Lock	l;		/* rpcs, rip, dead, nexttag, nextfid */
	Mntrpc	*rpcs;
	int	nrpc;
	Proc	*rip;		/* reading replies for everyone */
	int	dead;		/* the connection failed: every request fails */
	u16	nexttag;
	u64	tags[(NOTAG+1)/64];	/* in use: a bit each */
	u32	nextfid;
	u32	*freefid;	/* clunked, to be used again */
	int	nfree;
	int	maxfree;
	int	depth;		/* how many mounted trees its connection is a file in */
	QLock	wq;		/* one request written at a time */
	uchar	*rbuf;		/* a reply, as far as it has been read */
	u32	rn;
};

static Lock mntlock;		/* mnts, mntid */
static Mnt *mnts;
static u32 mntid;
static int mnttype;		/* #M's devtab index */

#define MNT(c)	((Mnt*)(c)->aux)

/* 9P's little-endian fields */
static uchar*
pbit(uchar *p, u64 v, int n)
{
	for(int i = 0; i < n; i++)
		p[i] = v >> (8*i);
	return p + n;
}

static u64
gbit(uchar *p, int n)
{
	u64 v;

	v = 0;
	for(int i = n-1; i >= 0; i--)
		v = v << 8 | p[i];
	return v;
}

static uchar*
pstr(uchar *p, char *s)
{
	usize n;

	n = strlen(s);
	p = pbit(p, n, 2);
	memmove(p, s, n);
	return p + n;
}

static Qid
gqid(uchar *p)
{
	Qid q;

	q.type = p[0];
	q.vers = gbit(p + 1, 4);
	q.path = gbit(p + 5, 8);
	return q;
}

static void
mntwake(Mnt *mt)
{
	/* mt->l is held: a waiter can't free its request under us */
	for(Mntrpc *r = mt->rpcs; r != nil; r = r->next)
		if(!r->done && !r->abandoned)
			wakeup(&r->r);
}

/* the connection has failed: wake everyone to see it */
static void
mntdead(Mnt *mt)
{
	ilock(&mt->l);
	mt->dead = 1;
	mntwake(mt);
	iunlock(&mt->l);
}

/* the reader gives up its part: a waiter takes it over */
static void
mntgate(Mnt *mt)
{
	ilock(&mt->l);
	mt->rip = nil;
	mntwake(mt);
	iunlock(&mt->l);
}

static void
rpcfree(Mntrpc *r)
{
	free(r->tbuf);
	free(r->rbuf);
	free(r);
}

/* take r out of mt's list; mt->l is held */
static void
unlinkrpc(Mnt *mt, Mntrpc *r)
{
	Mntrpc **l;

	for(l = &mt->rpcs; *l != nil; l = &(*l)->next)
		if(*l == r){
			*l = r->next;
			mt->nrpc--;
			if(r->tag != NOTAG)
				mt->tags[r->tag/64] &= ~(1ULL << (r->tag%64));
			break;
		}
	for(Mntrpc *f = mt->rpcs; f != nil; f = f->next)
		if(f->flushed == r)
			f->flushed = nil;
}

/* a request of tlen bytes with a tag of its own (or NOTAG, for Tversion) */
static Mntrpc*
mntralloc(Mnt *mt, u32 tlen, int notag)
{
	Mntrpc *r;
	u16 tag;

	r = malloc(sizeof *r);
	if(r == nil)
		error(Enomem);
	r->tbuf = malloc(tlen);
	r->rbuf = malloc(mt->msize);
	if(r->tbuf == nil || r->rbuf == nil){
		rpcfree(r);
		error(Enomem);
	}
	r->mt = mt;
	r->tlen = tlen;
	ilock(&mt->l);
	if(mt->dead || mt->nrpc >= Maxrpc){
		iunlock(&mt->l);
		rpcfree(r);
		error(mt->dead ? Ehungup : Emountbusy);
	}
	tag = NOTAG;
	if(!notag){
		/* at most Maxrpc bits are set, so this soon finds a clear one */
		do
			tag = mt->nexttag++;
		while(tag == NOTAG || (mt->tags[tag/64] & (1ULL << (tag%64))));
		mt->tags[tag/64] |= 1ULL << (tag%64);
	}
	r->tag = tag;
	r->next = mt->rpcs;
	mt->rpcs = r;
	mt->nrpc++;
	iunlock(&mt->l);
	return r;
}

/* done with r: freed, or left for the reader to free if the server may still answer it */
static void
mntrfree(Mnt *mt, Mntrpc *r)
{
	uchar *t, *b;

	ilock(&mt->l);
	if(r->sent && !r->done && !r->gone && !mt->dead){
		/* only its tag and flushed are needed now: the buffers go */
		r->abandoned = 1;
		t = r->tbuf;
		b = r->rbuf;
		r->tbuf = r->rbuf = nil;
		iunlock(&mt->l);
		free(t);
		free(b);
		return;
	}
	unlinkrpc(mt, r);
	iunlock(&mt->l);
	rpcfree(r);
}

/* the start of r's message: its header, then the fields from what's returned */
static uchar*
mnthdr(Mntrpc *r, int type)
{
	uchar *p;

	p = pbit(r->tbuf, r->tlen, 4);
	p = pbit(p, type, 1);
	return pbit(p, r->tag, 2);
}

/*
 * Send r's request. A failure may leave half a message sent, and then the
 * connection is done for; but a pipe takes a message whole or not at all
 * (devpipe.c), so one interrupted while it waited for room sent nothing.
 */
static void
mntsend(Mnt *mt, Mntrpc *r)
{
	qlock(&mt->wq);
	if(waserror()){
		if(strcmp(up->errstr, Eintr) != 0 || devtab[mt->c->type]->dc != '|')
			mntdead(mt);
		else{
			ilock(&mt->l);
			r->sent = 0;	/* nothing went: there's nothing to flush */
			iunlock(&mt->l);
		}
		qunlock(&mt->wq);
		nexterror();
	}
	ilock(&mt->l);
	if(mt->dead){
		iunlock(&mt->l);
		error(Ehungup);
	}
	r->sent = 1;		/* before the write: the reply may be read before the write returns */
	iunlock(&mt->l);
	devtab[mt->c->type]->write(mt->c, r->tbuf, r->tlen, 0);
	poperror();
	qunlock(&mt->wq);
}

/* some of a reply, at least a byte */
static u32
mntrd(Mnt *mt, uchar *buf, u32 n)
{
	long k;

	if(waserror()){
		if(strcmp(up->errstr, Eintr) != 0)
			mntdead(mt);
		nexterror();
	}
	k = devtab[mt->c->type]->read(mt->c, buf, n, 0);
	poperror();
	if(k <= 0 || (u32)k > n){
		mntdead(mt);
		error(Ehungup);
	}
	return k;
}

/* the reply just read, to the request it answers */
static void
mntdispatch(Mnt *mt, u32 n)
{
	Mntrpc *r, *x, *dead[2];
	int nd;

	nd = 0;
	ilock(&mt->l);
	for(r = mt->rpcs; r != nil; r = r->next)
		if(r->tag == gbit(mt->rbuf + 5, 2) && r->sent && !r->done && !r->gone)
			break;
	if(r == nil){
		iunlock(&mt->l);
		return;		/* nobody asked: dropped */
	}
	x = r->flushed;
	if(x != nil && !x->done)
		x->gone = 1;	/* a flush answered: the request it flushed won't be */
	if(r->abandoned){
		unlinkrpc(mt, r);
		dead[nd++] = r;
		if(x != nil && x->abandoned){
			unlinkrpc(mt, x);
			dead[nd++] = x;
		}
	}else{
		memmove(r->rbuf, mt->rbuf, n);
		r->rlen = n;
		r->done = 1;
		wakeup(&r->r);
	}
	iunlock(&mt->l);
	while(nd > 0)
		rpcfree(dead[--nd]);
}

/* read one whole reply and hand it on */
static void
mntrecv(Mnt *mt)
{
	u32 n;

	while(mt->rn < 4)
		mt->rn += mntrd(mt, mt->rbuf + mt->rn, 4 - mt->rn);
	n = gbit(mt->rbuf, 4);
	if(n < Hdrsz || n > mt->msize){
		mntdead(mt);
		error(Emountrpc);
	}
	while(mt->rn < n)
		mt->rn += mntrd(mt, mt->rbuf + mt->rn, n - mt->rn);
	mt->rn = 0;
	mntdispatch(mt, n);
}

static int
rpcwake(void *v)
{
	Mntrpc *r;

	r = v;
	return r->done || r->mt->rip == nil || r->mt->dead;
}

/* until r's reply comes: reading replies, or waiting while another process does */
static void
mntwait(Mnt *mt, Mntrpc *r)
{
	for(;;){
		ilock(&mt->l);
		if(r->done){
			iunlock(&mt->l);
			return;
		}
		if(mt->dead){
			iunlock(&mt->l);
			error(Ehungup);
		}
		if(mt->rip == nil){
			mt->rip = up;
			iunlock(&mt->l);
			if(waserror()){
				mntgate(mt);
				nexterror();
			}
			while(!r->done)		/* only the reader sets it */
				mntrecv(mt);
			poperror();
			mntgate(mt);
			return;
		}
		iunlock(&mt->l);
		up->psstate = "Mount";
		if(waserror()){
			up->psstate = nil;
			nexterror();
		}
		sleep(&r->r, rpcwake, r);
		poperror();
		up->psstate = nil;
	}
}

/*
 * r was interrupted: ask the server to forget it. 1 if r's reply came
 * after all (the request was done), 0 if it won't; the error string is
 * kept for the caller to pass on.
 */
static int
mntflush(Mnt *mt, Mntrpc *r)
{
	char err[ERRMAX];
	Mntrpc *volatile f;
	uchar *p;

	if(r->done)
		return 1;
	if(!r->sent || mt->dead || r->tag == NOTAG)
		return 0;
	kstrcpy(err, up->errstr, sizeof err);
	f = nil;
	if(!waserror()){
		f = mntralloc(mt, Hdrsz + 2, 0);
		p = mnthdr(f, Tflush);
		pbit(p, r->tag, 2);
		f->flushed = r;
		mntsend(mt, f);
		mntwait(mt, f);
		poperror();
	}
	kstrcpy(up->errstr, err, ERRMAX);
	if(f != nil)
		mntrfree(mt, f);
	return r->done;
}

/*
 * Send r and wait for its reply, which must be type's. A server's error
 * is the caller's: error(), or -1 with up->errstr set if soft. r is
 * freed if anything fails, and is the caller's to free otherwise.
 */
static int
mntrpc(Mnt *mt, Mntrpc *r, int type, int soft)
{
	char err[ERRMAX];
	u32 n;

	if(waserror()){
		if(!mntflush(mt, r)){
			mntrfree(mt, r);
			nexterror();
		}
	}else{
		mntsend(mt, r);
		mntwait(mt, r);
		poperror();
	}
	if(r->rlen >= Hdrsz + 2 && r->rbuf[4] == Rerror){
		n = gbit(r->rbuf + Hdrsz, 2);
		if(Hdrsz + 2 + n > r->rlen){
			mntrfree(mt, r);
			error(Emountrpc);
		}
		if(n >= sizeof err)
			n = sizeof err - 1;
		memmove(err, r->rbuf + Hdrsz + 2, n);
		err[n] = 0;
		mntrfree(mt, r);
		if(soft){
			kstrcpy(up->errstr, err, ERRMAX);
			return -1;
		}
		error(err);
	}
	if(r->rbuf[4] != type + 1){
		mntrfree(mt, r);
		error(Emountrpc);
	}
	return 0;
}

/* r's reply has at least n bytes after its header */
static void
replyhas(Mnt *mt, Mntrpc *r, u32 n)
{
	if(r->rlen < Hdrsz + n){
		mntrfree(mt, r);
		error(Emountrpc);
	}
}

static u32
newfid(Mnt *mt)
{
	u32 fid;

	ilock(&mt->l);
	if(mt->nfree > 0)
		fid = mt->freefid[--mt->nfree];
	else{
		fid = mt->nextfid++;
		if(fid == NOFID)
			fid = mt->nextfid++;
	}
	iunlock(&mt->l);
	return fid;
}

/* fid is clunked, or was never made: it may be used again (or not, if there's no memory to say so) */
static void
putfid(Mnt *mt, u32 fid)
{
	u32 *f, *old;
	int n;

	ilock(&mt->l);
	if(mt->nfree < mt->maxfree){
		mt->freefid[mt->nfree++] = fid;
		iunlock(&mt->l);
		return;
	}
	n = mt->maxfree;
	iunlock(&mt->l);
	f = malloc((n ? 2*n : 64) * sizeof f[0]);
	if(f == nil)
		return;
	ilock(&mt->l);
	if(mt->maxfree == n){
		/* nobody grew it meanwhile: f takes over, and the old one is freed below */
		memmove(f, mt->freefid, n * sizeof f[0]);
		old = mt->freefid;
		mt->freefid = f;
		mt->maxfree = n ? 2*n : 64;
		f = old;
	}
	if(mt->nfree < mt->maxfree)
		mt->freefid[mt->nfree++] = fid;
	iunlock(&mt->l);
	free(f);
}

/* the last reference: the connection is closed */
static void
mntput(Mnt *mt)
{
	Mnt **l;
	Mntrpc *r;

	ilock(&mntlock);
	if(decref(&mt->ref) > 0){
		iunlock(&mntlock);
		return;
	}
	for(l = &mnts; *l != nil; l = &(*l)->next)
		if(*l == mt){
			*l = mt->next;
			break;
		}
	iunlock(&mntlock);
	while((r = mt->rpcs) != nil){
		mt->rpcs = r->next;
		rpcfree(r);
	}
	mt->c->flag &= ~CMSG;
	cclose(mt->c);
	free(mt->freefid);
	free(mt->rbuf);
	free(mt);
}

/* agree the version and message size, or error */
static void
mntversion1(Mnt *mt, u32 msize)
{
	Mntrpc *r;
	uchar *p;
	u32 n, rmsize;
	char *v;

	r = mntralloc(mt, Hdrsz + 4 + 2 + 6, 1);
	p = mnthdr(r, Tversion);
	p = pbit(p, msize, 4);
	pstr(p, "9P2000");
	mntrpc(mt, r, Tversion, 0);
	replyhas(mt, r, 4 + 2);
	rmsize = gbit(r->rbuf + Hdrsz, 4);
	n = gbit(r->rbuf + Hdrsz + 4, 2);
	v = (char*)r->rbuf + Hdrsz + 6;
	if(Hdrsz + 6 + n > r->rlen || n != 6 || memcmp(v, "9P2000", 6) != 0){
		mntrfree(mt, r);
		error(Eversion);
	}
	mntrfree(mt, r);
	if(rmsize < Minmsize || rmsize > msize)
		error(Emountrpc);
	mt->msize = rmsize;
}

/* c's connection, made and its version agreed if it's new; a reference for the caller */
static Mnt*
mntget(Chan *c, u32 msize)
{
	Mnt *mt, *x;
	int ok, depth;

	if(msize == 0 || msize > Msize)
		msize = Msize;
	if(msize < Minmsize)
		error(Ebadarg);
	ilock(&mntlock);
	for(mt = mnts; mt != nil && mt->c != c; mt = mt->next)
		;
	if(mt != nil)
		incref(&mt->ref);
	iunlock(&mntlock);
	if(mt == nil){
		/* a server's file as the connection to another: each level costs error labels on every request */
		depth = c->type == mnttype ? MNT(c)->depth + 1 : 0;
		if(depth > Maxdepth)
			error(Emountdeep);
		mt = malloc(sizeof *mt);
		if(mt == nil)
			error(Enomem);
		mt->depth = depth;
		mt->rbuf = malloc(msize);
		if(mt->rbuf == nil){
			free(mt);
			error(Enomem);
		}
		mt->ref.ref = 1;
		mt->msize = msize;
		mt->c = c;
		qlock(&mt->vq);		/* new: nobody else has it */
		ilock(&mntlock);
		for(x = mnts; x != nil && x->c != c; x = x->next)
			;
		if(x != nil){
			/* another process made it meanwhile */
			incref(&x->ref);
			iunlock(&mntlock);
			free(mt->rbuf);
			free(mt);
			mt = x;
		}else{
			mt->id = ++mntid;
			incref(&c->ref);
			mt->next = mnts;
			mnts = mt;
			iunlock(&mntlock);
			c->flag |= CMSG;
			if(waserror()){
				qunlock(&mt->vq);
				mntput(mt);
				nexterror();
			}
			mntversion1(mt, msize);
			mt->ok = 1;
			poperror();
			qunlock(&mt->vq);
			return mt;
		}
	}
	qlock(&mt->vq);
	ok = mt->ok;
	qunlock(&mt->vq);
	if(!ok){
		mntput(mt);
		error(Eversion);
	}
	return mt;
}

u32
mntversion(Chan *c, u32 msize, char *version)
{
	Mnt *mt;

	mt = mntget(c, msize);
	msize = mt->msize;
	mntput(mt);
	kstrcpy(version, "9P2000", 16);
	return msize;
}

/* a Chan in mt's tree, with a reference to mt */
static Chan*
mntchan(Mnt *mt, u32 fid, Qid qid)
{
	Chan *c;

	c = newchan();
	c->type = mnttype;
	c->dev = mt->id;
	c->qid = qid;
	c->fid = fid;
	c->aux = mt;
	incref(&mt->ref);
	return c;
}

/* tell the server fid is done with, whatever happens */
static void
mntclunk(Mnt *mt, u32 fid)
{
	Mntrpc *r;
	uchar *p;

	r = mntralloc(mt, Hdrsz + 4, 0);
	p = mnthdr(r, Tclunk);
	pbit(p, fid, 4);
	mntrpc(mt, r, Tclunk, 0);
	mntrfree(mt, r);
	putfid(mt, fid);	/* answered: the server is done with it */
}

Chan*
mntattach(Chan *conn, char *spec)
{
	Mnt *volatile mt;
	Mntrpc *r;
	Chan *c;
	uchar *p;
	u32 fid;
	Qid qid;

	if(strlen(spec) > Maxelem)
		error(Etoolong);
	mt = mntget(conn, 0);
	if(waserror()){
		mntput(mt);
		nexterror();
	}
	fid = newfid(mt);
	r = mntralloc(mt, Hdrsz + 4 + 4 + 2 + strlen(eve) + 2 + strlen(spec), 0);
	p = mnthdr(r, Tattach);
	p = pbit(p, fid, 4);
	p = pbit(p, NOFID, 4);
	p = pstr(p, eve);
	pstr(p, spec);
	mntrpc(mt, r, Tattach, 0);
	replyhas(mt, r, Qidsz);
	qid = gqid(r->rbuf + Hdrsz);
	mntrfree(mt, r);
	if(waserror()){
		if(!waserror()){
			mntclunk(mt, fid);
			poperror();
		}
		nexterror();
	}
	c = mntchan(mt, fid, qid);
	poperror();
	if(waserror()){
		cclose(c);
		nexterror();
	}
	c->spec = kstrdup(spec);
	c->name = kstrdup("#M");
	poperror();
	poperror();
	mntput(mt);
	return c;
}

Chan*
mntconn(Chan *c)
{
	return MNT(c)->c;
}

static void
mntreset(void)
{
	mnttype = devno('M');
}

/* by mount() alone */
static Chan*
mntattachname(char *spec)
{
	USED(spec);
	error(Enoattach);
}

/* walk(c, nil) is a clone: a walk of no names to a new fid */
static Chan*
mntwalk(Chan *c, char *name)
{
	Mnt *mt;
	Mntrpc *r;
	Chan *nc;
	uchar *p;
	u32 fid;
	int nw;

	mt = MNT(c);
	if(name != nil && strlen(name) > Maxelem)
		error(Etoolong);
	nw = name != nil;
	fid = newfid(mt);
	r = mntralloc(mt, Hdrsz + 4 + 4 + 2 + (nw ? 2 + strlen(name) : 0), 0);
	p = mnthdr(r, Twalk);
	p = pbit(p, c->fid, 4);
	p = pbit(p, fid, 4);
	p = pbit(p, nw, 2);
	if(nw)
		pstr(p, name);
	if(mntrpc(mt, r, Twalk, 1) < 0){
		putfid(mt, fid);	/* the server's error: newfid wasn't made, and no such file as far as the walk goes */
		return nil;
	}
	replyhas(mt, r, 2);
	if(gbit(r->rbuf + Hdrsz, 2) != (u64)nw){
		/* walked nothing (which should have been an error): newfid wasn't made */
		mntrfree(mt, r);
		putfid(mt, fid);
		return nil;
	}
	replyhas(mt, r, 2 + nw*Qidsz);
	nc = nil;
	if(!waserror()){
		nc = mntchan(mt, fid, nw ? gqid(r->rbuf + Hdrsz + 2) : c->qid);
		poperror();
	}
	mntrfree(mt, r);
	if(nc == nil){
		if(!waserror()){
			mntclunk(mt, fid);
			poperror();
		}
		error(Enomem);
	}
	return nc;
}

/* a stat record from the server is well made, n bytes; its type and dev become #M's */
static void
statfix(Chan *c, uchar *p, u32 n)
{
	if(statcheck(p, n) < 0)
		error(Ebadstat);
	pbit(p + 2, 'M', 2);
	pbit(p + 4, c->dev, 4);
}

static int
mntstat(Chan *c, uchar *buf, int n)
{
	Mnt *mt;
	Mntrpc *volatile r;
	uchar *p;
	u32 ns;

	mt = MNT(c);
	r = mntralloc(mt, Hdrsz + 4, 0);
	p = mnthdr(r, Tstat);
	pbit(p, c->fid, 4);
	mntrpc(mt, r, Tstat, 0);
	if(waserror()){
		mntrfree(mt, r);
		nexterror();
	}
	if(r->rlen < Hdrsz + 2)
		error(Emountrpc);
	ns = gbit(r->rbuf + Hdrsz, 2);
	if(Hdrsz + 2 + ns != r->rlen)
		error(Emountrpc);
	statfix(c, r->rbuf + Hdrsz + 2, ns);
	if(n < BIT16SZ)
		error(Eshortstat);
	if((u32)n < ns){
		memmove(buf, r->rbuf + Hdrsz + 2, BIT16SZ);	/* the size alone, as convD2M gives */
		ns = BIT16SZ;
	}else
		memmove(buf, r->rbuf + Hdrsz + 2, ns);
	poperror();
	mntrfree(mt, r);
	return ns;
}

/* Topen or Tcreate's reply: c is open */
static void
mntopened(Chan *c, Mntrpc *r, int omode)
{
	replyhas(MNT(c), r, Qidsz + 4);
	c->qid = gqid(r->rbuf + Hdrsz);
	c->mode = openmode(omode);
	c->flag |= COPEN;
	c->offset = 0;
}

static Chan*
mntopen(Chan *c, int omode)
{
	Mnt *mt;
	Mntrpc *r;
	uchar *p;

	mt = MNT(c);
	openmode(omode);
	r = mntralloc(mt, Hdrsz + 4 + 1, 0);
	p = mnthdr(r, Topen);
	p = pbit(p, c->fid, 4);
	pbit(p, omode & (3|OTRUNC), 1);
	mntrpc(mt, r, Topen, 0);
	mntopened(c, r, omode);
	mntrfree(mt, r);
	return c;
}

static void
mntcreate(Chan *c, char *name, int omode, u32 perm)
{
	Mnt *mt;
	Mntrpc *r;
	uchar *p;

	mt = MNT(c);
	openmode(omode);
	if(strlen(name) > Maxelem)
		error(Etoolong);
	r = mntralloc(mt, Hdrsz + 4 + 2 + strlen(name) + 4 + 1, 0);
	p = mnthdr(r, Tcreate);
	p = pbit(p, c->fid, 4);
	p = pstr(p, name);
	p = pbit(p, perm, 4);
	pbit(p, omode & (3|OTRUNC), 1);
	mntrpc(mt, r, Tcreate, 0);
	mntopened(c, r, omode);
	mntrfree(mt, r);
}

static void
mntclose(Chan *c)
{
	Mnt *mt;

	mt = MNT(c);
	if(waserror()){
		mntput(mt);
		nexterror();
	}
	mntclunk(mt, c->fid);
	poperror();
	mntput(mt);
}

/* the fid is gone whether or not the file was removed */
static void
mntremove(Chan *c)
{
	Mnt *mt;
	Mntrpc *r;
	uchar *p;

	mt = MNT(c);
	if(waserror()){
		mntput(mt);
		nexterror();
	}
	r = mntralloc(mt, Hdrsz + 4, 0);
	p = mnthdr(r, Tremove);
	pbit(p, c->fid, 4);
	mntrpc(mt, r, Tremove, 0);
	mntrfree(mt, r);
	putfid(mt, c->fid);
	poperror();
	mntput(mt);
}

/* one Tread of up to n bytes, into buf; what it gave */
static long
mntread1(Chan *c, uchar *buf, long n, vlong off)
{
	Mnt *mt;
	Mntrpc *volatile r;
	uchar *p, *d;
	u32 k, o, len;

	mt = MNT(c);
	r = mntralloc(mt, Hdrsz + 4 + 8 + 4, 0);
	p = mnthdr(r, Tread);
	p = pbit(p, c->fid, 4);
	p = pbit(p, off, 8);
	pbit(p, n, 4);
	mntrpc(mt, r, Tread, 0);
	if(waserror()){
		mntrfree(mt, r);
		nexterror();
	}
	if(r->rlen < Hdrsz + 4)
		error(Emountrpc);
	k = gbit(r->rbuf + Hdrsz, 4);
	if(k > (u32)n || Hdrsz + 4 + k != r->rlen)
		error(Emountrpc);
	d = r->rbuf + Hdrsz + 4;
	if(c->qid.type & QTDIR)
		for(o = 0; o < k; o += len){
			/* whole records, each checked */
			if(o + BIT16SZ > k)
				error(Ebadstat);
			len = gbit(d + o, 2) + BIT16SZ;
			if(o + len > k)
				error(Ebadstat);
			statfix(c, d + o, len);
		}
	memmove(buf, d, k);
	poperror();
	mntrfree(mt, r);
	return k;
}

/* a file is read until n or a short reply; a directory once, whole records */
static long
mntread(Chan *c, void *va, long n, vlong off)
{
	uchar *buf;
	long got, want, k;
	u32 iounit;

	if(n <= 0)
		return 0;
	iounit = MNT(c)->msize - IOHDRSZ;
	buf = va;
	if(c->qid.type & QTDIR)
		return mntread1(c, buf, n > iounit ? iounit : n, off);
	for(got = 0; got < n; got += k){
		want = n - got;
		if(want > iounit)
			want = iounit;
		k = mntread1(c, buf + got, want, off + got);
		if(k < want){
			got += k;
			break;
		}
	}
	return got;
}

static long
mntwrite(Chan *c, void *va, long n, vlong off)
{
	Mnt *mt;
	Mntrpc *volatile r;
	uchar *buf, *p;
	long done, want;
	u32 k, iounit;

	mt = MNT(c);
	iounit = mt->msize - IOHDRSZ;
	buf = va;
	done = 0;
	do{
		want = n - done;
		if(want > iounit)
			want = iounit;
		r = mntralloc(mt, Hdrsz + 4 + 8 + 4 + want, 0);
		if(waserror()){
			mntrfree(mt, r);
			nexterror();
		}
		p = mnthdr(r, Twrite);
		p = pbit(p, c->fid, 4);
		p = pbit(p, off + done, 8);
		p = pbit(p, want, 4);
		memmove(p, buf + done, want);
		poperror();
		mntrpc(mt, r, Twrite, 0);
		if(r->rlen < Hdrsz + 4){
			mntrfree(mt, r);
			error(Emountrpc);
		}
		k = gbit(r->rbuf + Hdrsz, 4);
		mntrfree(mt, r);
		if(k > (u32)want)
			error(Emountrpc);
		done += k;
		if((long)k < want)
			break;
	}while(done < n);
	return done;
}

static int
mntwstat(Chan *c, uchar *buf, int n)
{
	Mnt *mt;
	Mntrpc *volatile r;
	uchar *p;

	mt = MNT(c);
	if(n < STATFIXLEN || (u32)n > mt->msize - (Hdrsz + 4 + 2))
		error(Ebadstat);
	r = mntralloc(mt, Hdrsz + 4 + 2 + n, 0);
	if(waserror()){
		mntrfree(mt, r);
		nexterror();
	}
	p = mnthdr(r, Twstat);
	p = pbit(p, c->fid, 4);
	p = pbit(p, n, 2);
	memmove(p, buf, n);
	poperror();
	mntrpc(mt, r, Twstat, 0);
	mntrfree(mt, r);
	return n;
}

Dev mntdevtab = {
	.dc = 'M',
	.name = "mnt",
	.reset = mntreset,
	.attach = mntattachname,
	.walk = mntwalk,
	.stat = mntstat,
	.open = mntopen,
	.create = mntcreate,
	.close = mntclose,
	.read = mntread,
	.write = mntwrite,
	.remove = mntremove,
	.wstat = mntwstat,
};
