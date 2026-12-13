#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>

/*
 * lib9p's server loop (9p.h): requests read one at a time, checked, and
 * handed to the server's operations; respond() packs the answer, does
 * what the answer means for the fid (open, walked, clunked), and
 * answers any flushes that waited for it.
 */

enum {
	Msize	= 8192 + IOHDRSZ,
	Maxfid	= 16384,	/* per connection: a client that leaks fids fails cleanly */
	Maxwork	= 64,		/* processes srvwork makes; past them it does the work itself */
};

void*
emalloc9p(usize n)
{
	void *v;

	if((v = mallocz(n, 1)) == nil)
		sysfatal("out of memory");
	return v;
}

char*
estrdup9p(char *s)
{
	char *t;

	if((t = strdup(s)) == nil)
		sysfatal("out of memory");
	return t;
}

static Fid*
lookfid(Srv *s, u32 fid)
{
	for(Fid *f = s->fids; f != nil; f = f->next)
		if(f->fid == fid)
			return f;
	return nil;
}

static void
addfid(Srv *s, Fid *f)
{
	f->next = s->fids;
	s->fids = f;
	s->nfid++;
}

static void
putfid(Srv *s, Fid *f)
{
	if(f == nil || --f->ref > 0)
		return;
	if(s->destroyfid != nil)
		s->destroyfid(f);
	free(f);
}

/* out of the table: it goes once no request has it */
static void
freefid(Srv *s, Fid *f)
{
	Fid **l;

	for(l = &s->fids; *l != nil; l = &(*l)->next)
		if(*l == f){
			*l = f->next;
			s->nfid--;
			putfid(s, f);
			return;
		}
}

static Fid*
newfid(u32 fid)
{
	Fid *f;

	f = emalloc9p(sizeof *f);
	f->fid = fid;
	f->omode = -1;
	f->ref = 1;
	return f;
}

static Req*
lookreq(Srv *s, u32 tag)
{
	for(Req *r = s->reqs; r != nil; r = r->next)
		if(r->tag == tag && !r->responded)
			return r;
	return nil;
}

static void
freereq(Req *r)
{
	putfid(r->srv, r->fid);
	free(r->buf);
	free(r->rbuf);
	free(r->strs);
	free(r);
}

static void
unlinkreq(Srv *s, Req *r)
{
	Req **l;

	for(l = &s->reqs; *l != nil; l = &(*l)->next)
		if(*l == r){
			*l = r->next;
			break;
		}
}

/* fid's walk to newfid, on a copy: the fid isn't changed unless every name is walked */
static void
swalk(Srv *s, Req *r)
{
	Fid *nf;
	char *e;
	Qid q;
	int i;

	if(r->fid->omode != -1){
		respond(r, "cannot walk an open fid");
		return;
	}
	if(r->ifcall.nwname > 0 && !(r->fid->qid.type & QTDIR)){
		respond(r, "walk in a non-directory");
		return;
	}
	if(r->ifcall.newfid != r->ifcall.fid && lookfid(s, r->ifcall.newfid) != nil){
		respond(r, "duplicate fid");
		return;
	}
	if(r->ifcall.newfid != r->ifcall.fid && s->nfid >= Maxfid){
		respond(r, "too many fids");
		return;
	}
	if(r->ifcall.nwname > 0 && s->walk1 == nil){
		respond(r, "no walk function");
		return;
	}
	nf = newfid(r->ifcall.newfid);
	nf->qid = r->fid->qid;
	if(s->clone != nil && (e = s->clone(r->fid, nf)) != nil){
		free(nf);
		respond(r, e);
		return;
	}
	e = nil;
	for(i = 0; i < r->ifcall.nwname; i++){
		if(!(nf->qid.type & QTDIR)){
			e = "walk in a non-directory";
			break;
		}
		if((e = s->walk1(nf, r->ifcall.wname[i], &q)) != nil)
			break;
		nf->qid = q;
		r->ofcall.wqid[i] = q;
	}
	r->ofcall.nwqid = i;
	if(i < r->ifcall.nwname){
		/* not all of it: nothing changes, and only the first failing is an error */
		if(s->destroyfid != nil)
			s->destroyfid(nf);
		free(nf);
		respond(r, i == 0 ? e : nil);
		return;
	}
	if(r->ifcall.newfid == r->ifcall.fid){
		/* the fid itself moves: its old self goes */
		freefid(s, r->fid);
		addfid(s, nf);
	}else{
		addfid(s, nf);
		r->newfid = nf;
	}
	respond(r, nil);
}

struct Work {
	Srv	*s;
	Req	*r;
	char	*(*f)(Req*, char*);
	long	sem;		/* there's work */
	int	pid;
	Work	*next;		/* idle */
	Work	*all;		/* on works */
};

void
srvlock(Srv *s)
{
	lock(&s->lk);
}

void
srvunlock(Srv *s)
{
	unlock(&s->lk);
}

/*
 * The server's Srv.notes, for the handlers: a process has one srv, and its
 * workers share its memory. A worker has a handler of its own, for flush,
 * so what the server lives through must be known there too: export's
 * interrupt, under carry, would otherwise end a worker waiting for work,
 * and the next request given it would never be answered.
 */
static char **srvnotes;

static int
survives(char *note)
{
	for(char **n = srvnotes; n != nil && *n != nil; n++)
		if(strcmp(*n, note) == 0)
			return 1;
	return 0;
}

static void
onnote(void *u, char *note)
{
	USED(u);
	noted(survives(note) ? NCONT : NDFLT);
}

static void
onflush(void *u, char *note)
{
	USED(u);
	noted(strcmp(note, "flush") == 0 || survives(note) ? NCONT : NDFLT);
}

static void
work(Work *w)
{
	char err[ERRMAX], *e;

	w->pid = getpid();
	notify(onflush);
	for(;;){
		e = w->f(w->r, err);
		srvlock(w->s);
		respond(w->r, e);
		w->r = nil;
		w->next = w->s->idle;
		w->s->idle = w;
		srvunlock(w->s);
		while(semacquire(&w->sem, 1) < 0)
			;		/* a flush that came late */
	}
}

void
srvwork(Req *r, char *(*f)(Req*, char*))
{
	char err[ERRMAX], *e;
	Work *w;
	Srv *s;
	int pid;

	s = r->srv;
	w = s->idle;
	if(w != nil){
		s->idle = w->next;
		w->r = r;
		w->f = f;
		r->work = w;
		semrelease(&w->sem, 1);
		return;
	}
	if(s->nwork < Maxwork && (w = mallocz(sizeof *w, 1)) != nil){
		w->s = s;
		w->r = r;
		w->f = f;
		r->work = w;
		pid = rfork(RFPROC|RFMEM|RFNOWAIT);
		if(pid == 0)
			work(w);
		if(pid > 0){
			w->pid = pid;
			w->all = s->works;
			s->works = w;
			s->nwork++;
			return;
		}
		r->work = nil;
		free(w);
	}
	srvunlock(s);
	e = f(r, err);
	srvlock(s);
	respond(r, e);
}

static void
dispatch(Srv *s, Req *r)
{
	Fcall *t;
	Req *o;
	int dir;

	t = &r->ifcall;
	switch(t->type){
	case Tversion:
	case Tauth:
	case Tattach:
	case Tflush:
		break;
	default:
		if((r->fid = lookfid(s, t->fid)) == nil){
			respond(r, "unknown fid");
			return;
		}
		r->fid->ref++;
	}
	switch(t->type){
	default:
		respond(r, "bad 9P message");
		return;
	case Tversion:
		while(s->fids != nil)
			freefid(s, s->fids);
		r->ofcall.msize = t->msize < s->msize ? t->msize : s->msize;
		r->ofcall.version = strncmp(t->version, "9P2000", 6) == 0 ? "9P2000" : "unknown";
		respond(r, nil);
		return;
	case Tauth:
		respond(r, "authentication not required");
		return;
	case Tattach:
		if(lookfid(s, t->fid) != nil){
			respond(r, "duplicate fid");
			return;
		}
		if(s->nfid >= Maxfid){
			respond(r, "too many fids");
			return;
		}
		r->fid = newfid(t->fid);
		r->fid->ref++;
		addfid(s, r->fid);
		if(s->attach != nil)
			s->attach(r);
		else
			respond(r, nil);
		return;
	case Tflush:
		o = lookreq(s, t->oldtag);
		if(o == nil || o == r || o->nflush >= (int)nelem(o->flush)){
			respond(r, nil);
			return;
		}
		r->oldreq = o;
		o->flush[o->nflush++] = r;
		if(o->work != nil)
			postnote(PNPROC, o->work->pid, "flush");
		else if(s->flush != nil)
			s->flush(r);
		return;
	case Twalk:
		swalk(s, r);
		return;
	case Topen:
		if(r->fid->omode != -1){
			respond(r, "fid already open");
			return;
		}
		if((r->fid->qid.type & QTDIR) && (t->mode & ~OTRUNC) != OREAD){
			respond(r, "is a directory");
			return;
		}
		r->ofcall.qid = r->fid->qid;
		if(s->open != nil)
			s->open(r);
		else
			respond(r, nil);
		return;
	case Tcreate:
		if(r->fid->omode != -1){
			respond(r, "fid already open");
			return;
		}
		if(!(r->fid->qid.type & QTDIR)){
			respond(r, "create in a non-directory");
			return;
		}
		if(s->create == nil){
			respond(r, "permission denied");
			return;
		}
		s->create(r);
		return;
	case Tread:
		if(r->fid->omode == -1 || (r->fid->omode & 3) == OWRITE){
			respond(r, "fid not open for reading");
			return;
		}
		dir = r->fid->qid.type & QTDIR;
		if(dir && t->offset != 0 && t->offset != r->fid->diroffset){
			respond(r, "bad offset in directory read");
			return;
		}
		if(t->count > s->msize - IOHDRSZ)
			t->count = s->msize - IOHDRSZ;
		r->rbuf = emalloc9p(t->count + 1);
		r->ofcall.data = r->rbuf;
		if(s->read == nil){
			respond(r, "no read function");
			return;
		}
		s->read(r);
		return;
	case Twrite:
		if(r->fid->omode == -1 || ((r->fid->omode & 3) != OWRITE && (r->fid->omode & 3) != ORDWR)){
			respond(r, "fid not open for writing");
			return;
		}
		if(s->write == nil){
			respond(r, "permission denied");
			return;
		}
		s->write(r);
		return;
	case Tclunk:
		freefid(s, r->fid);
		respond(r, nil);
		return;
	case Tremove:
		if(s->remove == nil){
			respond(r, "permission denied");
			return;
		}
		s->remove(r);
		return;
	case Tstat:
		if(s->stat == nil){
			respond(r, "no stat function");
			return;
		}
		s->stat(r);
		return;
	case Twstat:
		if(statcheck(t->stat, t->nstat) < 0){
			respond(r, "bad stat buffer");
			return;
		}
		r->strs = emalloc9p(t->nstat);
		convM2D(t->stat, t->nstat, &r->d, r->strs);
		if(s->wstat == nil){
			respond(r, "permission denied");
			return;
		}
		s->wstat(r);
		return;
	}
}

void
respond(Req *r, char *err)
{
	Srv *s;
	Fcall *t, *o;
	uchar *buf, *st;
	uint n;
	int ok;

	s = r->srv;
	t = &r->ifcall;
	o = &r->ofcall;
	if(r->responded)
		sysfatal("respond: a request answered twice (tag %d)", r->tag);
	r->responded = 1;
	st = nil;
	ok = err == nil;
	if(!ok){
		o->type = Rerror;
		o->ename = err;
	}
	switch(t->type){
	case Tattach:
		if(ok)
			r->fid->qid = o->qid;
		else
			freefid(s, r->fid);
		break;
	case Topen:
	case Tcreate:
		if(ok){
			r->fid->omode = t->mode;
			r->fid->qid = o->qid;
			r->fid->diroffset = 0;
			r->fid->dirindex = 0;
		}
		break;
	case Tread:
		if(ok && (r->fid->qid.type & QTDIR))
			r->fid->diroffset = t->offset + o->count;
		break;
	case Tremove:
		freefid(s, r->fid);	/* clunked whether or not the file went */
		break;
	case Tstat:
		if(ok){
			n = sizeD2M(&r->d);
			st = emalloc9p(n);
			convD2M(&r->d, st, n);
			o->stat = st;
			o->nstat = n;
		}
		break;
	}
	n = sizeS2M(o);
	buf = emalloc9p(n ? n : 1);
	if(n == 0 || n > s->msize || convS2M(o, buf, n) != n){
		/* too big to send (a long error string, say): say so instead */
		o->type = Rerror;
		o->ename = "reply too big";
		n = convS2M(o, buf, sizeS2M(o));
	}
	if(write(s->outfd, buf, n) != (long)n)
		fprint(2, "lib9p: write: %r\n");
	free(buf);
	free(st);
	unlinkreq(s, r);
	/* Rflush goes after the answer to what it flushed */
	for(int i = 0; i < r->nflush; i++)
		if(!r->flush[i]->responded)
			respond(r->flush[i], nil);
	if(t->type == Tflush && r->oldreq != nil){
		for(int i = 0; i < r->oldreq->nflush; i++)
			if(r->oldreq->flush[i] == r)
				r->oldreq->flush[i] = r->oldreq->flush[--r->oldreq->nflush];
	}
	freereq(r);
}

/* did the call that just failed fail for a note? */
static int
interrupted(void)
{
	char err[ERRMAX];

	err[0] = 0;
	errstr(err, sizeof err);
	return strcmp(err, "interrupted") == 0;
}

void
srv(Srv *s)
{
	Work *w;
	Req *r;
	uchar *buf;
	int n;

	if(s->msize == 0 || s->msize > Msize)
		s->msize = Msize;
	if(s->notes != nil){
		srvnotes = s->notes;
		notify(onnote);
	}
	for(;;){
		buf = emalloc9p(s->msize);
		n = read9pmsg(s->infd, buf, s->msize);
		if(n < 0 && interrupted()){
			/*
			 * a note this server lives through (Srv.notes): it isn't
			 * the connection's end. A message is written to a pipe
			 * whole, so none was half read.
			 */
			free(buf);
			continue;
		}
		if(n <= 0){
			free(buf);
			break;
		}
		r = emalloc9p(sizeof *r);
		r->buf = buf;
		r->srv = s;
		if(convM2S(buf, n, &r->ifcall) == 0){
			fprint(2, "lib9p: a malformed message, dropped\n");
			freereq(r);
			continue;
		}
		r->tag = r->ifcall.tag;
		r->ofcall.type = r->ifcall.type + 1;
		r->ofcall.tag = r->tag;
		srvlock(s);
		if(lookreq(s, r->tag) != nil){
			r->next = s->reqs;
			s->reqs = r;
			respond(r, "duplicate tag");
		}else{
			r->next = s->reqs;
			s->reqs = r;
			dispatch(s, r);
		}
		srvunlock(s);
	}
	/* nobody's left to answer: those still at something are waiting for it in vain */
	srvlock(s);
	for(w = s->works; w != nil; w = w->all)
		postnote(PNPROC, w->pid, "kill");
	while(s->fids != nil)
		freefid(s, s->fids);
	if(s->end != nil)
		s->end(s);
}

void
postmountsrv(Srv *s, char *name, char *mtpt, int flag)
{
	char path[256];
	int p[2], fd;

	if(pipe(p) < 0)
		sysfatal("pipe: %r");
	s->infd = s->outfd = p[1];
	/* posted first, so a name that's taken costs no process */
	if(name != nil){
		snprint(path, sizeof path, "/srv/%s", name);
		if((fd = create(path, OWRITE|OEXCL, 0600)) < 0)
			sysfatal("post %s: %r", path);
		if(fprint(fd, "%d", p[0]) < 0){
			remove(path);
			sysfatal("post %s: %r", path);
		}
		close(fd);
	}
	switch(rfork(RFPROC|RFNOWAIT|RFNOTEG|RFNAMEG|RFFDG)){
	case -1:
		sysfatal("rfork: %r");
	case 0:
		close(p[0]);
		if(s->start != nil)
			s->start(s);
		srv(s);
		exits(nil);
	}
	close(p[1]);
	/* after the fork: the mount's Tversion needs the server running */
	if(mtpt != nil && mount(p[0], -1, mtpt, flag, "") < 0)
		sysfatal("mount %s: %r", mtpt);
	close(p[0]);
}

void
readbuf(Req *r, void *s, long n)
{
	vlong off;
	long k;

	off = r->ifcall.offset;
	k = 0;
	if(off < n){
		k = n - off;
		if(k > (long)r->ifcall.count)
			k = r->ifcall.count;
		memmove(r->ofcall.data, (char*)s + off, k);
	}
	r->ofcall.count = k;
}

void
readstr(Req *r, char *s)
{
	readbuf(r, s, strlen(s));
}

void
dirread9p(Req *r, Dirgen *gen, void *aux)
{
	uchar *p, *e;
	Dir d;
	uint n;
	long i;

	p = (uchar*)r->ofcall.data;
	e = p + r->ifcall.count;
	i = r->ifcall.offset == 0 ? 0 : r->fid->dirindex;
	for(;; i++){
		memset(&d, 0, sizeof d);
		if(gen(i, &d, aux) < 0)
			break;
		n = convD2M(&d, p, e - p);
		if(n <= BIT16SZ)
			break;		/* the next read starts with it */
		p += n;
	}
	r->fid->dirindex = i;
	r->ofcall.count = p - (uchar*)r->ofcall.data;
}
