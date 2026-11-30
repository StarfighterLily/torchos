#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #|, pipes (docs/files.md, "Devices"). Each attach makes a new pipe: a
 * directory holding data and data1, two ends that both read and write,
 * what's written to one being read from the other through a 64 KB buffer
 * each way. pipe() opens both ends of a new one.
 *
 * A read takes what's there, up to what was asked, waiting only if
 * there's nothing; it reads 0 once the other end is closed and the buffer
 * empty. A write of up to 64 KB waits for room for all of it and then
 * goes in whole, so one interrupted while it waits has written nothing
 * (a 9P message on a mount's connection is never cut in two); a longer
 * one goes in as room comes. if the other end is closed it fails
 * with Ehungup and the note "sys: write on closed pipe", as Plan 9's.
 * Bytes are a stream: write boundaries aren't kept.
 *
 * One reader and one writer at a time each way (QLocks), so the buffer's
 * indexes need the spin lock only to be read and moved: the copying in
 * and out of user memory, which may fault, is done without it. Reading
 * and writing don't need the big lock.
 */

enum {
	Qdir,
	Qdata0,
	Qdata1,

	Pipesize = 64*1024,
};

typedef struct Queue Queue;
struct Queue {
	Lock	l;
	uchar	*buf;
	u64	r, w;		/* bytes ever read and written: w-r are waiting */
	int	noreader;	/* its reading end is closed */
	int	nowriter;	/* its writing end is closed */
	QLock	rlk, wlk;	/* one reader, one writer */
	u64	want;		/* the writer's: room it waits for */
	Rendez	rr, wr;		/* a reader waiting for bytes, a writer for room */
};

typedef struct Pipe Pipe;
struct Pipe {
	Ref	ref;		/* Chans that point here */
	int	id;
	Queue	q[2];		/* q[0] is read from data0 and written by data1; q[1] the other way */
	Lock	l;
	int	open[2];	/* data0 and data1 open */
};

static Lock pipeidlock;
static int pipeid;

static Dirtab pipedir[] = {
	{".",		{Qdir, 0, QTDIR},	0,	DMDIR|0500},
	{"data",	{Qdata0, 0, QTFILE},	0,	0600},
	{"data1",	{Qdata1, 0, QTFILE},	0,	0600},
};

#define PIPE(c)	((Pipe*)(c)->aux)
#define TYPE(q)	((int)((q).path & 3))

/* both buffers are committed (docs/kernel.md, "Commit") from attach until here */
static void
freepipe(Pipe *p)
{
	free(p->q[0].buf);
	free(p->q[1].buf);
	free(p);
	uncommit(2*Pipesize >> PGSHIFT);
}

static Chan*
pipeattach(char *spec)
{
	Pipe *p;
	Chan *c;

	if(commit(2*Pipesize >> PGSHIFT) < 0)
		error(Enomem);
	p = malloc(sizeof *p);
	if(p == nil){
		uncommit(2*Pipesize >> PGSHIFT);
		error(Enomem);
	}
	p->q[0].buf = malloc(Pipesize);
	p->q[1].buf = malloc(Pipesize);
	if(p->q[0].buf == nil || p->q[1].buf == nil){
		freepipe(p);
		error(Enomem);
	}
	p->ref.ref = 1;
	ilock(&pipeidlock);
	p->id = ++pipeid;
	iunlock(&pipeidlock);
	if(waserror()){
		freepipe(p);
		nexterror();
	}
	c = devattach('|', spec);
	poperror();
	c->aux = p;
	c->qid.path = (u64)p->id << 2 | Qdir;
	return c;
}

static int
pipegen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	Qid q;
	int r;

	r = devgen(c, name, tab, ntab, i, dp);
	if(r == 1){
		/* each pipe's files have qids of their own */
		q = dp->qid;
		q.path |= (u64)PIPE(c)->id << 2;
		dp->qid = q;
	}
	return r;
}

static Chan*
pipewalk(Chan *c, char *name)
{
	Chan *nc;

	nc = devwalk(c, name, pipedir, nelem(pipedir), pipegen);
	if(nc != nil)
		incref(&PIPE(c)->ref);
	return nc;
}

static int
pipestat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, pipedir, nelem(pipedir), pipegen);
}

static Chan*
pipeopen(Chan *c, int omode)
{
	Pipe *p;
	int t;

	c = devopen(c, omode, pipedir, nelem(pipedir), pipegen);
	t = TYPE(c->qid);
	if(t == Qdata0 || t == Qdata1){
		p = PIPE(c);
		ilock(&p->l);
		p->open[t - Qdata0]++;
		iunlock(&p->l);
	}
	return c;
}

/* the last of one end closed: what it read has no reader, what it wrote no more writer */
static void
endclosed(Pipe *p, int end)
{
	Queue *rq, *wq;

	rq = &p->q[end];
	wq = &p->q[!end];
	ilock(&rq->l);
	rq->noreader = 1;
	iunlock(&rq->l);
	ilock(&wq->l);
	wq->nowriter = 1;
	iunlock(&wq->l);
	wakeup(&rq->wr);	/* a writer to this end learns it's gone */
	wakeup(&wq->rr);	/* a reader of the other end gets end of file */
}

static void
pipeclose(Chan *c)
{
	Pipe *p;
	int t, last;

	p = PIPE(c);
	t = TYPE(c->qid);
	if((c->flag & COPEN) && (t == Qdata0 || t == Qdata1)){
		ilock(&p->l);
		last = --p->open[t - Qdata0] == 0;
		iunlock(&p->l);
		if(last)
			endclosed(p, t - Qdata0);
	}
	if(decref(&p->ref) == 0)
		freepipe(p);
}

static int
readable(void *v)
{
	Queue *q;

	q = v;
	return q->w != q->r || q->nowriter;
}

static int
writable(void *v)
{
	Queue *q;

	q = v;
	return Pipesize - (q->w - q->r) >= q->want || q->noreader;
}

static long
piperead(Chan *c, void *va, long n, vlong off)
{
	Queue *q;
	uchar *buf;
	u64 r, avail;
	long k, got;

	USED(off);
	if(TYPE(c->qid) == Qdir)
		return devdirread(c, va, n, pipedir, nelem(pipedir), pipegen);
	q = &PIPE(c)->q[TYPE(c->qid) - Qdata0];
	buf = va;
	qlock(&q->rlk);
	if(waserror()){
		up->psstate = nil;
		qunlock(&q->rlk);
		nexterror();
	}
	up->psstate = "Pipe";
	while(!readable(q))
		sleep(&q->rr, readable, q);
	up->psstate = nil;
	ilock(&q->l);
	r = q->r;
	avail = q->w - r;
	iunlock(&q->l);
	if((u64)n > avail)
		n = avail;
	for(got = 0; got < n; got += k){
		k = Pipesize - (r + got) % Pipesize;
		if(k > n - got)
			k = n - got;
		memmove(buf + got, q->buf + (r + got) % Pipesize, k);
	}
	ilock(&q->l);
	q->r += n;
	iunlock(&q->l);
	wakeup(&q->wr);
	poperror();
	qunlock(&q->rlk);
	return n;
}

static long
pipewrite(Chan *c, void *va, long n, vlong off)
{
	Queue *q;
	uchar *buf;
	u64 w, room;
	long k, done, part;

	USED(off);
	if(TYPE(c->qid) == Qdir)
		error(Eisdir);
	q = &PIPE(c)->q[!(TYPE(c->qid) - Qdata0)];
	buf = va;
	qlock(&q->wlk);
	if(waserror()){
		up->psstate = nil;
		qunlock(&q->wlk);
		nexterror();
	}
	for(done = 0; done < n; done += part){
		q->want = n - done <= Pipesize ? (u64)(n - done) : 1;
		up->psstate = "Pipe";
		while(!writable(q))
			sleep(&q->wr, writable, q);
		up->psstate = nil;
		ilock(&q->l);
		if(q->noreader){
			iunlock(&q->l);
			/* a mount's connection: the server's end is the one gone, and the client only sees errors */
			if(!(c->flag & CMSG))
				postnote(up, "sys: write on closed pipe");
			error(Ehungup);
		}
		w = q->w;
		room = Pipesize - (w - q->r);
		iunlock(&q->l);
		part = n - done;
		if((u64)part > room)
			part = room;
		for(long got = 0; got < part; got += k){
			k = Pipesize - (w + got) % Pipesize;
			if(k > part - got)
				k = part - got;
			memmove(q->buf + (w + got) % Pipesize, buf + done + got, k);
		}
		ilock(&q->l);
		q->w += part;
		iunlock(&q->l);
		wakeup(&q->rr);
	}
	poperror();
	qunlock(&q->wlk);
	return n;
}

Dev pipedevtab = {
	.dc = '|',
	.name = "pipe",
	.nobig = 1,
	.attach = pipeattach,
	.walk = pipewalk,
	.stat = pipestat,
	.open = pipeopen,
	.create = devcreate,
	.close = pipeclose,
	.read = piperead,
	.write = pipewrite,
	.remove = devremove,
	.wstat = devwstat,
};
