#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>
#include <gfx.h>
#include "dat.h"

/*
 * Lantern's files (lantern(4)). Attached with no name the tree is
 * /n/lantern's: ctl, new, snarf, kbd, mouse, stat and wait, and a directory for each window.
 * Attached with a window's number it's what that window's programs have
 * bound over /dev: cons, consctl, kbd, mouse, snarf, and win, the window's
 * own directory.
 *
 * A file's qid is its window's number (0 for none) and which file it is.
 * What a read gives of a file that's text made up as it's read (ctl, text)
 * is made once, at the first read from 0, and kept with the fid.
 */

enum {
	/* the root's */
	Qroot,
	Qrctl,
	Qnew,
	Qrsnarf,
	Qrkbd,
	Qrmouse,
	Qstat,
	Qrwait,

	/* a window's root, and what's in it */
	Qwroot,
	Qcons,
	Qconsctl,
	Qkbd,
	Qmouse,
	Qsnarf,
	Qwin,		/* the directory win; and N, in the root */

	/* win's, and N's */
	Qctl,
	Qimage,
	Qlabel,
	Qtext,
	Qwait,
};

typedef struct Ent Ent;
struct Ent {
	char	*name;
	int	q;
	u32	mode;
};

static Ent rootents[] = {
	{"ctl",		Qrctl,		0600},
	{"kbd",		Qrkbd,		0200},
	{"mouse",	Qrmouse,	0200},
	{"new",		Qnew,		0600},
	{"snarf",	Qrsnarf,	0600},
	{"stat",	Qstat,		0400},
	{"wait",	Qrwait,		0400},
};

static Ent wrootents[] = {
	{"cons",	Qcons,		0600},
	{"consctl",	Qconsctl,	0600},
	{"kbd",		Qkbd,		0400},
	{"mouse",	Qmouse,		0400},
	{"snarf",	Qsnarf,		0600},
	{"win",		Qwin,		DMDIR|0500},
};

static Ent winents[] = {
	{"ctl",		Qctl,		0600},
	{"image",	Qimage,		0400},
	{"label",	Qlabel,		0600},
	{"text",	Qtext,		0400},
	{"wait",	Qwait,		0400},
};

enum {
	Maxwatch	= 16,		/* opens of /n/lantern/wait at once */
	Nwatchq		= 4096,
	Defdock		= 24,		/* a window made docked, when it isn't told how high */
};

/*
 * An open of /n/lantern/wait: every window's changes since, each line led
 * by the window's number, till they're read. One that's let too many wait
 * is told overflow, and nothing more till it has read that.
 */
typedef struct Watch Watch;
struct Watch {
	char	q[Nwatchq];
	int	n;
	int	over;
	Rq	r;
};

static Watch *watches[Maxwatch];

/* a fid's: where it is, and what it's been told */
typedef struct Aux Aux;
struct Aux {
	Window	*w;		/* nil in the root */
	int	dotdot;		/* win's parent: the window's root, or the root */
	char	*text;		/* what's read, once it's made */
	long	ntext;
	char	*in;		/* what's been written, until it's closed: snarf */
	long	nin;
	int	made;		/* new: the number of the window made */
	Watch	*watch;		/* /n/lantern/wait, open */
};

static char owner[] = "torch";
static u32 started;

#define QPATH(w, q)	((u64)((w) != nil ? (w)->id : 0) << 8 | (q))
#define QTYPE(p)	((int)((p) & 0xff))

static char Edeleted[] = "window deleted";
static char Enofile[] = "file does not exist";
static char Eperm[] = "permission denied";
static char Enomem[] = "out of memory";

static Qid
qid(Window *w, int q)
{
	Qid d;

	d.path = QPATH(w, q);
	d.vers = 0;
	d.type = q == Qroot || q == Qwroot || q == Qwin ? QTDIR : QTFILE;
	return d;
}

void
queuereq(Rq *q, Req *r)
{
	r->aux = nil;
	if(q->first == nil)
		q->first = r;
	else
		q->last->aux = r;
	q->last = r;
}

static Req*
dequeue(Rq *q)
{
	Req *r;

	r = q->first;
	q->first = r->aux;
	if(q->first == nil)
		q->last = nil;
	return r;
}

static int
unqueue(Rq *q, Req *r)
{
	Req *p, *prev;

	prev = nil;
	for(p = q->first; p != nil; prev = p, p = p->aux)
		if(p == r){
			if(prev == nil)
				q->first = r->aux;
			else
				prev->aux = r->aux;
			if(q->last == r)
				q->last = prev;
			return 1;
		}
	return 0;
}

/* the whole lines that fit in the oldest read */
static void
watchread(Watch *wa)
{
	Req *r;
	int n;

	while(wa->r.first != nil && wa->n > 0){
		r = wa->r.first;
		n = wa->n;
		if(n > (int)r->ifcall.count){
			for(n = r->ifcall.count; n > 0 && wa->q[n-1] != '\n'; n--)
				;
			if(n == 0)
				n = r->ifcall.count;
		}
		reply(&wa->r, wa->q, n);
		memmove(wa->q, wa->q + n, wa->n - n);
		wa->n -= n;
		if(wa->n == 0)
			wa->over = 0;
	}
}

void
watchsay(int id, char *change)
{
	char line[160];
	Watch *wa;
	int n;

	n = snprint(line, sizeof line, "%d %s", id, change);
	for(int i = 0; i < Maxwatch; i++){
		if((wa = watches[i]) == nil || wa->over)
			continue;
		if(wa->n + n > Nwatchq - 16){
			wa->n = snprint(wa->q, sizeof wa->q, "overflow\n");
			wa->over = 1;
		}else{
			memmove(wa->q + wa->n, line, n);
			wa->n += n;
		}
		watchread(wa);
	}
}

void
reply(Rq *q, char *data, long n)
{
	Req *r;

	r = dequeue(q);
	if(n > (long)r->ifcall.count)
		n = r->ifcall.count;
	memmove(r->ofcall.data, data, n);
	r->ofcall.count = n;
	respond(r, nil);
}

void
replyerr(Rq *q, char *err)
{
	Req *r;

	while(q->first != nil){
		r = dequeue(q);
		r->ofcall.count = 0;
		respond(r, err);
	}
}

static void
fsattach(Req *r)
{
	Window *w;
	Aux *a;

	w = nil;
	if(r->ifcall.aname[0] != 0 && (w = winbyid(atoi(r->ifcall.aname))) == nil){
		respond(r, "no such window");
		return;
	}
	a = emalloc9p(sizeof *a);
	a->w = w;
	if(w != nil)
		w->ref++;
	r->fid->aux = a;
	r->ofcall.qid = qid(w, w != nil ? Qwroot : Qroot);
	respond(r, nil);
}

static char*
fsclone(Fid *old, Fid *new)
{
	Aux *a, *b;

	a = old->aux;
	b = emalloc9p(sizeof *b);
	b->w = a->w;
	b->dotdot = a->dotdot;
	if(b->w != nil)
		b->w->ref++;
	new->aux = b;
	return nil;
}

static Ent*
ents(int q, int *n)
{
	switch(q){
	case Qroot:
		*n = nelem(rootents);
		return rootents;
	case Qwroot:
		*n = nelem(wrootents);
		return wrootents;
	case Qwin:
		*n = nelem(winents);
		return winents;
	}
	*n = 0;
	return nil;
}

static char*
fswalk1(Fid *fid, char *name, Qid *out)
{
	Window *w;
	Ent *e;
	Aux *a;
	int q, n, id;
	char *p;

	a = fid->aux;
	q = QTYPE(fid->qid.path);
	if(strcmp(name, "..") == 0){
		if(q == Qwin && a->dotdot == Qwroot)
			q = Qwroot;
		else if(q == Qwin || q == Qroot){
			if(a->w != nil)
				winput(a->w);
			a->w = nil;
			q = Qroot;
		}
		*out = qid(a->w, q);
		return nil;
	}
	e = ents(q, &n);
	for(int i = 0; i < n; i++)
		if(strcmp(e[i].name, name) == 0){
			if(a->w != nil && a->w->gone)
				return Edeleted;
			a->dotdot = q;
			*out = qid(a->w, e[i].q);
			return nil;
		}
	if(q == Qroot){
		id = strtol(name, &p, 10);
		if(*p == 0 && name[0] != '0' && (w = winbyid(id)) != nil){
			a->w = w;
			w->ref++;
			a->dotdot = Qroot;
			*out = qid(w, Qwin);
			return nil;
		}
	}
	return Enofile;
}

/* the last of a kind of file closed */
static void
closed(Window *w, int q)
{
	switch(q){
	case Qcons:
		if(--w->ncons == 0 && !w->gone)
			windelete(w);		/* whoever was in it has ended */
		break;
	case Qconsctl:
		if(--w->nctl == 0){
			w->raw = 0;
			w->noecho = 0;
			w->nsecret = 0;
		}
		break;
	case Qkbd:
		if(--w->nkbd == 0)
			w->kr = w->kw;
		break;
	case Qmouse:
		if(--w->nmouse == 0)
			w->mr = w->mw;
		break;
	case Qwait:
		w->nwait--;
		break;
	case Qrwait:
		break;
	case Qimage:
		if(--w->nimage == 0 && !w->gone)
			wintext(w);
		break;
	}
}

/* what was written to snarf: UTF-8 */
static void
newsnarf(Aux *a)
{
	Rune *r;
	char *s, *e;
	int n;

	if((r = malloc((usize)a->nin * sizeof(Rune) + 1)) == nil)
		return;
	e = a->in + a->nin;
	for(n = 0, s = a->in; s < e; n++)
		s += chartorune(&r[n], s);
	setsnarf(r, n);
	free(r);
}

static void
fsdestroyfid(Fid *fid)
{
	Aux *a;
	int q;

	if((a = fid->aux) == nil)
		return;
	q = QTYPE(fid->qid.path);
	if(a->watch != nil){
		for(int i = 0; i < Maxwatch; i++)
			if(watches[i] == a->watch)
				watches[i] = nil;
		free(a->watch);
	}
	if(fid->omode != -1){
		if(a->w != nil)
			closed(a->w, q);
		if((q == Qsnarf || q == Qrsnarf) && (fid->omode & 3) != OREAD && a->in != nil)
			newsnarf(a);
	}
	if(a->w != nil)
		winput(a->w);
	free(a->text);
	free(a->in);
	free(a);
}

static Ent*
entof(int q)
{
	Ent *e;
	int n;

	for(int d = Qroot; d <= Qwin; d++){
		e = ents(d, &n);
		for(int i = 0; i < n; i++)
			if(e[i].q == q)
				return &e[i];
	}
	return nil;
}

static void
fsopen(Req *r)
{
	static int need[] = {[OREAD] = 0400, [OWRITE] = 0200, [ORDWR] = 0600, [OEXEC] = 0100};
	Window *w;
	Ent *e;
	Aux *a;
	int q, want;

	a = r->fid->aux;
	w = a->w;
	q = QTYPE(r->fid->qid.path);
	if(w != nil && w->gone){
		respond(r, Edeleted);
		return;
	}
	e = entof(q);
	want = need[r->ifcall.mode & 3];
	if(e != nil && !(e->mode & DMDIR) && (e->mode & want) != (u32)want){
		respond(r, Eperm);
		return;
	}
	switch(q){
	case Qcons:
		w->ncons++;
		break;
	case Qconsctl:
		w->nctl++;
		break;
	case Qkbd:
		if(w->nkbd > 0){
			respond(r, "file in use");
			return;
		}
		w->nkbd++;
		break;
	case Qmouse:
		if(w->nmouse > 0){
			respond(r, "file in use");
			return;
		}
		w->nmouse++;
		break;
	case Qimage:
		w->nimage++;
		break;
	case Qwait:
		w->nwait++;
		w->changes[0] = 0;	/* from now on */
		break;
	case Qrwait:
		for(int i = 0; i < Maxwatch; i++)
			if(watches[i] == nil){
				a->watch = watches[i] = emalloc9p(sizeof *a->watch);
				break;
			}
		if(a->watch == nil){
			respond(r, "too many reading wait");
			return;
		}
		break;
	case Qsnarf:
	case Qrsnarf:
		if((r->ifcall.mode & 3) != OREAD)
			a->in = emalloc9p(1);
		break;
	}
	respond(r, nil);
}

static void
fillstat(Dir *d, Window *w, int q, char *name, u32 mode)
{
	memset(d, 0, sizeof *d);
	d->qid = qid(w, q);
	d->mode = mode;
	d->atime = d->mtime = started;
	d->name = name;
	d->uid = d->gid = d->muid = owner;
}

/* windows in the order of their numbers, for the root's directory */
static Window*
nth(int n)
{
	Window *w;
	int last;

	last = 0;
	for(;; n--){
		w = nil;
		for(int i = 0; i < nstack; i++)
			if(stack[i]->id > last && (w == nil || stack[i]->id < w->id))
				w = stack[i];
		if(w == nil || n == 0)
			return w;
		last = w->id;
	}
}

static int
dirgen(int i, Dir *d, void *v)
{
	static char num[16];
	Window *w;
	Fid *fid;
	Ent *e;
	Aux *a;
	int q, n;

	fid = v;
	a = fid->aux;
	q = QTYPE(fid->qid.path);
	e = ents(q, &n);
	if(i < n){
		fillstat(d, a->w, e[i].q, e[i].name, e[i].mode);
		return 0;
	}
	if(q != Qroot || (w = nth(i - n)) == nil)
		return -1;
	snprint(num, sizeof num, "%d", w->id);
	fillstat(d, w, Qwin, num, DMDIR|0500);
	return 0;
}

static void
fsstat(Req *r)
{
	static char num[16];
	Ent *e;
	Aux *a;
	int q;

	a = r->fid->aux;
	q = QTYPE(r->fid->qid.path);
	e = entof(q);
	if(q == Qroot || q == Qwroot)
		fillstat(&r->d, a->w, q, "/", DMDIR|0500);
	else if(q == Qwin && a->dotdot == Qroot){
		snprint(num, sizeof num, "%d", a->w->id);
		fillstat(&r->d, a->w, q, num, DMDIR|0500);
	}else
		fillstat(&r->d, a->w, q, e->name, e->mode);
	respond(r, nil);
}

/* s quoted as rc would, if it needs it */
static char*
quoted(char *s, char *buf, char *e)
{
	char *p, *d;

	for(p = s; *p != 0 && strchr(" \t'#", *p) == nil; p++)
		;
	if(*p == 0 && p > s)
		return s;
	d = buf;
	*d++ = '\'';
	for(p = s; *p != 0 && d < e - 3; p++){
		if(*p == '\'')
			*d++ = '\'';
		*d++ = *p;
	}
	*d++ = '\'';
	*d = 0;
	return buf;
}

static char*
ctltext(Window *w)
{
	char q[2*Nlabel + 4];

	if(w->help){
		w->help = 0;
		return smprint("size w h\nmove x y\nlabel text\nhidden\nshown\ncurrent\ntop\nbottom\n"
			"max\nleft\nright\nrestore\ndock top|bottom|none [h]\nattention\nflush x y w h\ndelete\n");
	}
	return smprint("size %d %d\nmove %d %d\nlabel %s\n%s\n%s%s%s%s", w->w, w->h, w->r.x0, w->r.y0,
		quoted(w->label, q, q + sizeof q), w->hidden ? "hidden" : "shown", w == current ? "current\n" : "",
		w->placed == Pmax ? "max\n" : "", w->dock == Dtop ? "dock top\n" : w->dock == Dbottom ? "dock bottom\n" : "",
		w->attention ? "attention\n" : "");
}

/* facts, not commands: so each line starts # and it can still be written back (files.md, "The ctl grammar") */
static char*
rootctltext(void)
{
	Rect f;

	f = freerect();
	return smprint("# screen %d %d\n# free %d %d %d %d\n# frame %d %d\n# scale %d\n", scr->w, scr->h,
		f.x0, f.y0, f.x1 - f.x0, f.y1 - f.y0, Border, Title, scale);
}

static char*
snarftext(void)
{
	char *s, *p;

	if((s = malloc((usize)nsnarf * UTFmax + 1)) == nil)
		return nil;
	p = s;
	for(int i = 0; i < nsnarf; i++)
		p += runetochar(p, &snarf[i]);
	*p = 0;
	return s;
}

/* the text a file reads as, made at the first read of it */
static char*
maketext(Aux *a, int q)
{
	static char err[ERRMAX];
	char buf[128];
	Window *w;

	w = a->w;
	free(a->text);
	a->text = nil;
	a->ntext = 0;
	switch(q){
	case Qctl:
		a->text = ctltext(w);
		break;
	case Qrctl:
		a->text = rootctltext();
		break;
	case Qlabel:
		a->text = smprint("%s", w->label);
		break;
	case Qconsctl:
		a->text = smprint("%s\necho %s\nhistory %s\n", w->raw ? "rawon" : "rawoff", w->noecho ? "off" : "on", w->nohist ? "off" : "on");
		break;
	case Qimage:
		winimage(w, buf, sizeof buf);
		if(buf[0] == 0){
			snprint(err, sizeof err, "%r");
			return err;
		}
		a->text = smprint("%s", buf);
		break;
	case Qtext:
		a->text = textutf(&w->t, &a->ntext);
		break;
	case Qsnarf:
	case Qrsnarf:
		a->text = snarftext();
		break;
	case Qstat:
		a->text = smprint("paints %llu ms %llu\n", npaint, nspaint / 1000000);
		break;
	case Qnew:
		a->text = a->made != 0 ? smprint("%d\n", a->made) : smprint("");
		break;
	}
	if(a->text == nil)
		return Enomem;
	if(q != Qtext)
		a->ntext = strlen(a->text);
	return nil;
}

static void
fsread(Req *r)
{
	Window *w;
	Aux *a;
	char *e;
	int q;

	a = r->fid->aux;
	w = a->w;
	q = QTYPE(r->fid->qid.path);
	if(r->fid->qid.type & QTDIR){
		dirread9p(r, dirgen, r->fid);
		respond(r, nil);
		return;
	}
	if(w != nil && w->gone && q != Qwait){
		/* at its end, for whoever is reading; a script that has just found it gone is told so */
		r->ofcall.count = 0;
		respond(r, q == Qcons || q == Qkbd || q == Qmouse ? nil : Edeleted);
		return;
	}
	switch(q){
	case Qcons:
		queuereq(&w->consr, r);
		consread(w);
		return;
	case Qkbd:
		queuereq(&w->kbdr, r);
		kbdread(w);
		return;
	case Qmouse:
		queuereq(&w->mouser, r);
		mouseread(w);
		return;
	case Qwait:
		if(w->gone && w->changes[0] == 0){
			r->ofcall.count = 0;
			respond(r, nil);
			return;
		}
		queuereq(&w->waitr, r);
		waitread(w);
		return;
	case Qrwait:
		queuereq(&a->watch->r, r);
		watchread(a->watch);
		return;
	}
	if((r->ifcall.offset == 0 || a->text == nil) && (e = maketext(a, q)) != nil){
		respond(r, e);
		return;
	}
	readbuf(r, a->text, a->ntext);
	respond(r, nil);
}

/* a number from -32768 to 32767: 0 if it isn't one */
static int
num(char *s, int *v)
{
	char *p;
	long n;

	n = strtol(s, &p, 10);
	if(*s == 0 || *p != 0 || n < -32768 || n > 32767)
		return 0;
	*v = n;
	return 1;
}

static int
dockedge(char *s)
{
	if(strcmp(s, "top") == 0)
		return Dtop;
	if(strcmp(s, "bottom") == 0)
		return Dbottom;
	if(strcmp(s, "none") == 0)
		return Dnone;
	return -1;
}

static char*
ctlcmd(Window *w, int nf, char **f)
{
	static char err[ERRMAX];
	Rect in;
	int v[4];

	for(int i = 1; i < nf && i <= 4; i++)
		v[i-1] = 0;
	if(strcmp(f[0], "label") == 0 && nf == 2){
		setlabel(w, f[1]);
		return nil;
	}
	if(strcmp(f[0], "dock") == 0 && (nf == 2 || nf == 3)){
		if((v[0] = dockedge(f[1])) < 0)
			return "bad edge";
		v[1] = 0;
		if(nf == 3 && (!num(f[2], &v[1]) || v[1] <= 0))
			return "bad height";
		if(windock(w, v[0], v[1]) < 0){
			snprint(err, sizeof err, "%r");
			return err;
		}
		return nil;
	}
	for(int i = 1; i < nf && i <= 4; i++)
		if(!num(f[i], &v[i-1])){
			snprint(err, sizeof err, "not a number: %s", f[i]);
			return err;
		}
	if(strcmp(f[0], "size") == 0 && nf == 3){
		if(v[0] <= 0 || v[1] <= 0)
			return "bad size";
		w->placed = Pnone;
		if(winresize(w, v[0], v[1]) < 0){
			snprint(err, sizeof err, "%r");
			return err;
		}
	}else if(strcmp(f[0], "move") == 0 && nf == 3){
		/* where it is is allowed, so that what ctl reads can be written back */
		if(w->dock && (v[0] != w->r.x0 || v[1] != w->r.y0))
			return "window is docked";
		w->placed = Pnone;
		winmove(w, v[0], v[1]);
	}else if(strcmp(f[0], "max") == 0 && nf == 1)
		winplace(w, Pmax);
	else if(strcmp(f[0], "left") == 0 && nf == 1)
		winplace(w, Pleft);
	else if(strcmp(f[0], "right") == 0 && nf == 1)
		winplace(w, Pright);
	else if(strcmp(f[0], "restore") == 0 && nf == 1)
		winplace(w, Pnone);
	else if(strcmp(f[0], "attention") == 0 && nf == 1)
		winattention(w);
	else if(strcmp(f[0], "hidden") == 0 && nf == 1)
		winhide(w, 1);
	else if(strcmp(f[0], "shown") == 0 && nf == 1)
		winhide(w, 0);
	else if(strcmp(f[0], "current") == 0 && nf == 1){
		winhide(w, 0);
		wincurrent(w);
	}else if(strcmp(f[0], "top") == 0 && nf == 1)
		wintop(w);
	else if(strcmp(f[0], "bottom") == 0 && nf == 1)
		winbottom(w);
	else if(strcmp(f[0], "delete") == 0 && nf == 1)
		windelete(w);
	else if(strcmp(f[0], "help") == 0 && nf == 1)
		w->help = 1;
	else if(strcmp(f[0], "flush") == 0 && nf == 5){
		if(w->graphic && !w->hidden && v[2] > 0 && v[3] > 0){
			in = inside(w);
			damage(rectisect(rectat(in.x0 + v[0], in.y0 + v[1], v[2], v[3]), in));
		}
	}else{
		snprint(err, sizeof err, "unknown control message: %s", f[0]);
		return err;
	}
	return nil;
}

static char*
consctlcmd(Window *w, int nf, char **f)
{
	static char err[ERRMAX];
	int on;

	if(nf == 1 && strcmp(f[0], "rawon") == 0)
		w->raw = 1;
	else if(nf == 1 && strcmp(f[0], "rawoff") == 0)
		w->raw = 0;
	else if(nf == 2 && ((on = strcmp(f[1], "on") == 0) || strcmp(f[1], "off") == 0)
	&& (strcmp(f[0], "echo") == 0 || strcmp(f[0], "history") == 0)){
		if(f[0][0] == 'e')
			w->noecho = !on;
		else
			w->nohist = !on;
	}else{
		snprint(err, sizeof err, "unknown control message: %s", f[0]);
		return err;
	}
	return nil;
}

/*
 * new [-hide] [-dock top|bottom] [-r x y w h] [command]: the command is
 * the rest of the line, for rc -c.
 */
static char*
newcmd(Aux *a, char *line)
{
	static char err[ERRMAX];
	char *p;
	Window *w;
	Rect r;
	int v[4], hide, dock, i;

	p = line;
	while(*p == ' ' || *p == '\t')
		p++;
	if(strncmp(p, "new", 3) != 0 || (p[3] != 0 && p[3] != ' ' && p[3] != '\t')){
		snprint(err, sizeof err, "unknown control message: %s", line);
		return err;
	}
	p += 3;
	r = rect(0, 0, 0, 0);
	hide = 0;
	dock = Dnone;
	for(;;){
		while(*p == ' ' || *p == '\t')
			p++;
		if(strncmp(p, "-hide", 5) == 0 && (p[5] == 0 || p[5] == ' ')){
			hide = 1;
			p += 5;
			continue;
		}
		if(strncmp(p, "-dock ", 6) == 0){
			p += 6;
			if(strncmp(p, "top", 3) == 0 && (p[3] == 0 || p[3] == ' ')){
				dock = Dtop;
				p += 3;
			}else if(strncmp(p, "bottom", 6) == 0 && (p[6] == 0 || p[6] == ' ')){
				dock = Dbottom;
				p += 6;
			}else
				return "bad edge";
			continue;
		}
		if(strncmp(p, "-r ", 3) != 0)
			break;
		p += 3;
		for(i = 0; i < 4; i++){
			v[i] = strtol(p, &p, 10);
			if((*p != ' ' && *p != 0) || v[i] < -32768 || v[i] > 32767)
				return "bad rectangle";
		}
		if(v[2] <= 0 || v[3] <= 0)
			return "bad rectangle";
		r = rectat(v[0], v[1], v[2], v[3]);
	}
	if((w = winnew(r, p, hide)) == nil){
		snprint(err, sizeof err, "%r");
		return err;
	}
	a->made = w->id;
	if(dock != Dnone)
		windock(w, dock, rectempty(r) ? Defdock*scale : r.y1 - r.y0);
	return nil;
}

/* a write to kbd or mouse: what would have come from the device */
static char*
inject(int q, char *line)
{
	char *f[6], l[Nkbdl];
	int nf, v[3];

	if(q == Qrkbd){
		if((line[0] != 'd' && line[0] != 'u') || line[1] != ' ' || strlen(line) >= Nkbdl - 1)
			return "bad key";
		snprint(l, sizeof l, "%s\n", line);
		kbdevent(l);
		return nil;
	}
	if(line[0] != 'm')
		return "bad mouse";
	nf = tokenize(line + 1, f, nelem(f));
	if(nf < 3 || !num(f[0], &v[0]) || !num(f[1], &v[1]) || !num(f[2], &v[2]))
		return "bad mouse";
	mouseevent(v[0], v[1], v[2]);
	return nil;
}

/* each line of a write to a control file */
static char*
lines(Aux *a, int q, char *s)
{
	static char whole[1024];
	char *e, *f[18], *err;
	int nf;

	for(; s != nil && *s != 0; s = e){
		if((e = strchr(s, '\n')) != nil)
			*e++ = 0;
		while(*s == ' ' || *s == '\t')
			s++;
		if(*s == 0 || *s == '#')
			continue;
		if(a->w != nil && a->w->gone)
			return Edeleted;
		err = nil;
		if(q == Qnew)
			err = newcmd(a, s);
		else if(q == Qrkbd || q == Qrmouse)
			err = inject(q, s);
		else if(q == Qrctl){
			/* nothing to set yet: what it reads are # lines */
			static char u[ERRMAX];

			snprint(u, sizeof u, "unknown control message: %s", s);
			err = u;
		}else{
			snprint(whole, sizeof whole, "%s", s);
			nf = tokenize(s, f, nelem(f));
			if(nf > 16)
				return "too many words";
			if(nf == 0)
				continue;
			err = q == Qctl ? ctlcmd(a->w, nf, f) : consctlcmd(a->w, nf, f);
			if(err != nil && strncmp(err, "unknown", 7) == 0){
				static char u[ERRMAX];

				snprint(u, sizeof u, "unknown control message: %s", whole);
				err = u;
			}
		}
		if(err != nil)
			return err;
	}
	return nil;
}

static void
fswrite(Req *r)
{
	char buf[1024], *p, *e;
	vlong end;
	Window *w;
	Aux *a;
	int q, n;

	a = r->fid->aux;
	w = a->w;
	n = r->ifcall.count;
	q = QTYPE(r->fid->qid.path);
	r->ofcall.count = n;
	if(w != nil && w->gone){
		respond(r, Edeleted);
		return;
	}
	switch(q){
	case Qcons:
		textoutput(w, r->ifcall.data, n);
		respond(r, nil);
		return;
	case Qsnarf:
	case Qrsnarf:
		end = (vlong)r->ifcall.offset + n;
		if((vlong)r->ifcall.offset < 0 || end > Maxsnarf){
			respond(r, "too long");
			return;
		}
		if(end > a->nin){
			if((p = realloc(a->in, end + 1)) == nil){
				respond(r, Enomem);
				return;
			}
			memset(p + a->nin, ' ', end - a->nin);
			a->in = p;
			a->nin = end;
		}
		memmove(a->in + r->ifcall.offset, r->ifcall.data, n);
		respond(r, nil);
		return;
	}
	if(n >= (int)sizeof buf){
		respond(r, "write too long for a control file");
		return;
	}
	memmove(buf, r->ifcall.data, n);
	buf[n] = 0;
	if(q == Qlabel){
		if((p = strchr(buf, '\n')) != nil)
			*p = 0;
		setlabel(w, buf);
		respond(r, nil);
		return;
	}
	e = lines(a, q, buf);
	respond(r, e);
}

static void
fsflush(Req *r)
{
	Req *o;
	Aux *a;
	Window *w;

	o = r->oldreq;
	a = o->fid != nil ? o->fid->aux : nil;
	if(a != nil && a->watch != nil && unqueue(&a->watch->r, o)){
		respond(o, "interrupted");
		return;
	}
	if(a == nil || (w = a->w) == nil)
		return;
	if(unqueue(&w->consr, o) || unqueue(&w->kbdr, o) || unqueue(&w->mouser, o) || unqueue(&w->waitr, o))
		respond(o, "interrupted");
}

Srv fs = {
	.attach = fsattach,
	.walk1 = fswalk1,
	.clone = fsclone,
	.open = fsopen,
	.read = fsread,
	.write = fswrite,
	.stat = fsstat,
	.flush = fsflush,
	.destroyfid = fsdestroyfid,
};

void
fsinit(void)
{
	started = time(nil);
}
