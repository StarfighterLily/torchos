#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #g, named shared memory (docs/files.md, "Devices"; Plan 9's segment(3)):
 * one directory for the machine, in which mkdir makes a segment, a
 * directory of two files. Writing "size N" to its ctl gives it N bytes of
 * memory, committed whole, once; data reads and writes them; segattach
 * with its name maps them into a process. Removing the directory takes
 * the name away; the memory stays while any process has it attached.
 *
 * Every #g segment has an address of its own in the range kept for them,
 * [UGSEGBASE, UGSEGTOP), above where exec and "shared" segments go and
 * below the stack's reservation (docs/kernel.md, "The address spaces").
 * So it is at the same address in every process, pointers in it mean the
 * same to all of them, and attaching it can't collide with a process's
 * own segments or another #g segment: a segment removed while attached
 * keeps its place (on gsegs.gone) until putseg says it has gone.
 *
 * Qid paths: the root is 0, a segment's directory, ctl and data are its
 * number << 2 with Qdir, Qctl or Qdata; numbers are never used twice, so
 * a file open on a removed segment never reaches a new one of its name.
 */

enum {
	Maxgseg	= 64,		/* segments at once, for the machine (docs/kernel.md, "Tables and limits") */
	Ctlmax	= 128,		/* a write to ctl */

	Qroot	= 0,
	Qdir	= 1,
	Qctl,
	Qdata,
};

typedef struct Gseg Gseg;
struct Gseg {
	Gseg	*next;
	char	*name;
	u64	id;
	u32	perm;		/* mkdir's, the owner's bits alone mattering (D7) */
	Segment	*s;		/* nil until it has a size */
};

static struct {
	QLock	l;
	Gseg	*list;		/* by name, newest first */
	Gseg	*gone;		/* removed, still attached: their places kept */
	int	n;		/* on both lists, for Maxgseg */
	u64	nextid;
} gsegs = {.nextid = 1};

static char gname[Maxelem+1];	/* a Dir's name, which must outlast gseggen (one CPU runs the kernel) */

static Gseg*
gsegbyid(u64 id)
{
	Gseg *g;

	for(g = gsegs.list; g != nil; g = g->next)
		if(g->id == id)
			return g;
	return nil;
}

static Gseg*
gsegbyname(char *name)
{
	Gseg *g;

	for(g = gsegs.list; g != nil; g = g->next)
		if(strcmp(g->name, name) == 0)
			return g;
	return nil;
}

static void
gsegdir(Chan *c, Gseg *g, int q, Dir *dp)
{
	Qid qid;
	vlong len;
	char *name;
	u32 perm;

	qid.path = g->id << 2 | q;
	qid.vers = 0;
	qid.type = q == Qdir ? QTDIR : QTFILE;
	len = 0;
	perm = g->perm & 0666;
	switch(q){
	case Qdir:
		kstrcpy(gname, g->name, sizeof gname);
		name = gname;
		perm = DMDIR | (g->perm & 0777);
		break;
	case Qctl:
		name = "ctl";
		break;
	default:
		name = "data";
		if(g->s != nil)
			len = g->s->top - g->s->base;
		break;
	}
	devdir(c, qid, name, len, eve, perm, dp);
}

static int
gseggen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	Gseg *g;
	Qid q;
	int r;

	USED(tab);
	USED(ntab);
	r = -1;
	qlock(&gsegs.l);
	g = c->qid.path == Qroot ? nil : gsegbyid(c->qid.path >> 2);
	if(i == DEVDOTDOT || (c->qid.path != Qroot && g == nil)){
		/* the parent of everything is the root, and so is what was in a segment since removed */
		if(i == DEVDOTDOT){
			q.path = Qroot;
			q.vers = 0;
			q.type = QTDIR;
			devdir(c, q, "#g", 0, eve, DMDIR|0777, dp);
			r = 1;
		}
	}else if(c->qid.path == Qroot){
		if(name != nil)
			g = gsegbyname(name);
		else
			for(g = gsegs.list; g != nil && i > 0; g = g->next)
				i--;
		if(g != nil){
			gsegdir(c, g, Qdir, dp);
			r = 1;
		}
	}else if(!(c->qid.type & QTDIR)){
		if(i == 0){
			gsegdir(c, g, c->qid.path & 3, dp);
			r = 1;
		}
	}else if(i < 2){
		gsegdir(c, g, Qctl + i, dp);
		r = 1;
	}
	qunlock(&gsegs.l);
	return r;
}

static Chan*
segattach(char *spec)
{
	return devattach('g', spec);
}

static Chan*
segwalk(Chan *c, char *name)
{
	return devwalk(c, name, nil, 0, gseggen);
}

/* a segment's directory isn't among its own entries, which devstat looks in: it's described here */
static int
segstat(Chan *c, uchar *db, int n)
{
	Dir d;
	Gseg *g;
	uint k;

	if((c->qid.path & 3) != Qdir)
		return devstat(c, db, n, nil, 0, gseggen);
	qlock(&gsegs.l);
	g = gsegbyid(c->qid.path >> 2);
	if(g == nil){
		qunlock(&gsegs.l);
		error(Enonexist);
	}
	gsegdir(c, g, Qdir, &d);	/* its name in gname, as gseggen's */
	qunlock(&gsegs.l);
	k = convD2M(&d, db, n);
	if(k == 0)
		error(Eshortstat);
	return k;
}

static Chan*
segopen(Chan *c, int omode)
{
	return devopen(c, omode, nil, 0, gseggen);
}

/* mkdir: a segment with no memory yet */
static void
segcreate(Chan *c, char *name, int omode, u32 perm)
{
	Gseg *g;

	if(c->qid.path != Qroot || !(perm & DMDIR))
		error(Eperm);
	if(strlen(name) > Maxelem)
		error(Etoolong);
	if(strcmp(name, "shared") == 0)
		error(Eexist);		/* segattach's own class, which no name of ours may hide */
	g = malloc(sizeof *g);
	if(g == nil)
		error(Enomem);
	memset(g, 0, sizeof *g);
	if(waserror()){
		free(g->name);
		free(g);
		nexterror();
	}
	g->name = kstrdup(name);
	g->perm = perm & 0777;
	qlock(&gsegs.l);
	if(gsegbyname(name) != nil){
		qunlock(&gsegs.l);
		error(Eexist);
	}
	if(gsegs.n >= Maxgseg){
		qunlock(&gsegs.l);
		errorf("#g: %d segments already", Maxgseg);
	}
	g->id = gsegs.nextid++;
	g->next = gsegs.list;
	gsegs.list = g;
	gsegs.n++;
	qunlock(&gsegs.l);
	poperror();
	c->qid.path = g->id << 2 | Qdir;
	c->qid.vers = 0;
	c->qid.type = QTDIR;
	c->mode = openmode(omode);
	c->flag |= COPEN;
	c->offset = 0;
	c->dri = 0;
}

static void
segclose(Chan *c)
{
	USED(c);
}

/* the segment behind c, with a reference for the caller; error if it's gone or has no memory */
static Segment*
gsegmem(Chan *c)
{
	Gseg *g;
	Segment *s;

	qlock(&gsegs.l);
	g = gsegbyid(c->qid.path >> 2);
	s = g != nil ? g->s : nil;
	if(s != nil)
		incref(&s->ref);
	qunlock(&gsegs.l);
	if(g == nil)
		error(Enonexist);
	if(s == nil)
		error("segment has no size yet");
	return s;
}

/*
 * data: the segment's bytes, a page at a time through a buffer, since the
 * caller's memory may be this very segment, attached, and a fault on it
 * wants the lock held here.
 */
static long
gsegrw(Chan *c, char *buf, long n, vlong off, int write)
{
	Segment *s;
	Page **slot, *p;
	char *tmp;
	usize size, o;
	long k, done;

	s = gsegmem(c);
	tmp = nil;
	if(waserror()){
		free(tmp);
		putseg(s);
		nexterror();
	}
	size = s->top - s->base;
	if(off < 0)
		error(Ebadarg);
	if((u64)off >= size || n <= 0){
		if(write && n > 0)
			error("write beyond the segment's end");
		poperror();
		putseg(s);
		return 0;
	}
	if((u64)n > size - off){
		if(write)
			error("write beyond the segment's end");
		n = size - off;
	}
	tmp = malloc(PGSIZE);
	if(tmp == nil)
		error(Enomem);
	for(done = 0; done < n; done += k){
		o = (off + done) & (PGSIZE-1);
		k = PGSIZE - o;
		if(k > n - done)
			k = n - done;
		if(write)
			memmove(tmp, buf + done, k);
		qlock(&s->lk);
		if(waserror()){
			qunlock(&s->lk);
			nexterror();
		}
		slot = segslot(s, s->base + PGTRUNC(off + done), write);
		p = slot != nil ? *slot : nil;
		if(p == nil && write){
			p = pagealloc(0, Ouser);	/* committed when the segment was made */
			if(p == nil)
				error(Enomem);
			memset(pageva(p), 0, PGSIZE);
			*slot = p;
		}
		if(write)
			memmove((char*)pageva(p) + o, tmp, k);
		else if(p != nil)
			memmove(tmp, (char*)pageva(p) + o, k);
		else
			memset(tmp, 0, k);
		poperror();
		qunlock(&s->lk);
		if(!write)
			memmove(buf + done, tmp, k);
	}
	poperror();
	free(tmp);
	putseg(s);
	return n;
}

static long
segread(Chan *c, void *buf, long n, vlong off)
{
	char tmp[Ctlmax];
	Gseg *g;

	switch(c->qid.path & 3){
	case Qroot:		/* the root, and a segment's directory */
	case Qdir:
		return devdirread(c, buf, n, nil, 0, gseggen);
	case Qctl:
		qlock(&gsegs.l);
		g = gsegbyid(c->qid.path >> 2);
		if(g == nil){
			qunlock(&gsegs.l);
			error(Enonexist);
		}
		if(g->s == nil)
			snprint(tmp, sizeof tmp, "size 0\n");
		else
			snprint(tmp, sizeof tmp, "size %llu\n# va %#lx\n", (u64)(g->s->top - g->s->base), g->s->base);
		qunlock(&gsegs.l);
		return readstr(off, buf, n, tmp);
	}
	return gsegrw(c, buf, n, off, 0);
}

/* a decimal number of bytes; -1 if it isn't one or is past the range */
static vlong
bytesof(char *s)
{
	u64 v;

	if(*s < '0' || *s > '9')
		return -1;
	v = 0;
	for(; *s != 0; s++){
		if(*s < '0' || *s > '9' || v > (UGSEGTOP - UGSEGBASE) / 10)
			return -1;
		v = v*10 + (*s - '0');
	}
	return v > UGSEGTOP - UGSEGBASE ? -1 : (vlong)v;
}

/* the lowest place in the range for len bytes that no named segment has; 0 if there's none */
static uintptr
gsegplace(usize len)
{
	uintptr va;
	Gseg *g;
	Segment *s;

	va = UGSEGBASE;
again:
	if(va + len > UGSEGTOP || va + len < va)
		return 0;
	for(int i = 0; i < 2; i++)
		for(g = i == 0 ? gsegs.list : gsegs.gone; g != nil; g = g->next)
			if((s = g->s) != nil && s->base < va + len && s->top > va){
				va = s->top;
				goto again;
			}
	return va;
}

/* size N: the segment's memory, once; writing what it has changes nothing */
static void
gsegsize(Gseg *g, char *arg)
{
	vlong v;
	usize len;
	uintptr va;

	v = bytesof(arg);
	if(v < 0)
		errorf("bad size: %s", arg);
	len = PGROUND(v);
	if(g->s != nil){
		if(len == (usize)(g->s->top - g->s->base))
			return;
		errorf("size is %llu: it can't be changed", (u64)(g->s->top - g->s->base));
	}
	if(len == 0)
		return;		/* as an unsized segment's ctl reads */
	va = gsegplace(len);
	if(va == 0)
		errorf("no room for %llu bytes among the named segments", (u64)len);
	g->s = newseg(Sshared, va, va + len);
	g->s->named = 1;
}

static long
segwrite(Chan *c, void *buf, long n, vlong off)
{
	char tmp[Ctlmax], copy[Ctlmax], *f[3], *q, *e;
	Gseg *g;
	int nf;

	switch(c->qid.path & 3){
	case Qroot:
	case Qdir:
		error(Eisdir);
	case Qdata:
		return gsegrw(c, buf, n, off, 1);
	}
	if(n >= Ctlmax)
		error(Etoobig);
	memmove(tmp, buf, n);
	tmp[n] = 0;
	qlock(&gsegs.l);
	if(waserror()){
		qunlock(&gsegs.l);
		nexterror();
	}
	g = gsegbyid(c->qid.path >> 2);
	if(g == nil)
		error(Enonexist);
	for(q = tmp; *q != 0; q = e){
		e = strchr(q, '\n');
		if(e != nil)
			*e++ = 0;
		else
			e = q + strlen(q);
		nf = strlen(q);
		if(nf > 0 && q[nf-1] == '\r')
			q[nf-1] = 0;
		if(*q == 0 || *q == '#')
			continue;
		kstrcpy(copy, q, sizeof copy);
		nf = 0;
		while(nf < (int)nelem(f)){
			while(*q == ' ' || *q == '\t')
				*q++ = 0;
			if(*q == 0)
				break;
			f[nf++] = q;
			while(*q != 0 && *q != ' ' && *q != '\t')
				q++;
		}
		if(nf == 2 && strcmp(f[0], "size") == 0)
			gsegsize(g, f[1]);
		else
			errorf("unknown control message: %s", copy);
	}
	poperror();
	qunlock(&gsegs.l);
	return n;
}

static void
gsegfree(Gseg *g)
{
	free(g->name);
	free(g);
}

/*
 * rm: the name goes, and with it the directory's hold on the memory. A
 * segment with memory waits on gsegs.gone, keeping its place, until
 * putseg finds its last reference gone (gsegfreed), which may be now.
 */
static void
segremove(Chan *c)
{
	Gseg *g, **l;
	Segment *s;

	if((c->qid.path & 3) != Qdir)
		error(Eperm);
	qlock(&gsegs.l);
	for(l = &gsegs.list; (g = *l) != nil; l = &g->next)
		if(g->id == c->qid.path >> 2)
			break;
	if(g == nil){
		qunlock(&gsegs.l);
		error(Enonexist);
	}
	*l = g->next;
	s = g->s;
	if(s == nil)
		gsegs.n--;
	else{
		g->next = gsegs.gone;
		gsegs.gone = g;
	}
	qunlock(&gsegs.l);
	if(s == nil)
		gsegfree(g);
	else
		putseg(s);	/* g may be gone after */
}

/* putseg: the last reference to a segment of ours has gone, so its place may be had */
void
gsegfreed(Segment *s)
{
	Gseg *g, **l;

	qlock(&gsegs.l);
	for(l = &gsegs.gone; (g = *l) != nil; l = &g->next)
		if(g->s == s)
			break;
	if(g == nil)
		panic("gsegfreed: a named segment not removed");
	*l = g->next;
	gsegs.n--;
	qunlock(&gsegs.l);
	gsegfree(g);
}

/*
 * segattach of a name in #g: the segment, at its own address, if #g isn't
 * in the caller's device mask and the owner's bits let it be read and
 * written. Nil if no segment has the name, for segattach to try its
 * classes. va may be nil or the segment's address; len 0 or no more than
 * its size: the whole segment is attached either way.
 */
Segment*
gsegattach(char *name, uintptr va, usize len)
{
	Gseg *g;
	Segment *s;
	char *err;

	if(!devunmasked(up, 'g'))
		error(Enoattach);	/* whatever the name, so a confined program learns nothing of #g */
	qlock(&gsegs.l);
	g = gsegbyname(name);
	if(g == nil){
		qunlock(&gsegs.l);
		return nil;
	}
	s = g->s;
	if(s == nil)
		err = "segment has no size yet";
	else if((g->perm & 0600) != 0600)
		err = Eperm;
	else if((va != 0 && va != s->base) || len > (usize)(s->top - s->base))
		err = Ebadarg;
	else{
		incref(&s->ref);
		qunlock(&gsegs.l);
		return s;
	}
	qunlock(&gsegs.l);
	error(err);
}

Dev segdevtab = {
	.dc = 'g',
	.name = "seg",
	.attach = segattach,
	.walk = segwalk,
	.stat = segstat,
	.open = segopen,
	.create = segcreate,
	.close = segclose,
	.read = segread,
	.write = segwrite,
	.remove = segremove,
	.wstat = devwstat,
};
