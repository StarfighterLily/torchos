#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #s, posts (docs/files.md, "File servers"), Plan 9's srv: one directory
 * for the whole machine, in which a process creates a file and writes the
 * number of one of its open file descriptors to it. Opening that name
 * afterwards gives the same open file, a pipe to a server usually, so
 * other processes can mount it. Removing the post drops its reference; a
 * post created ORCLOSE goes when its creator's descriptor closes.
 *
 * A post's qid path is a number handed out as posts are made, so a file
 * open on an old post never reaches a new one of the same name. The root
 * is path 0.
 */

enum {
	Maxsrv	= 1024,		/* posts at once, for the machine (docs/kernel.md, "Limits") */
	Fdmax	= 16,		/* the decimal number written to a post */
};

typedef struct Srv Srv;
struct Srv {
	Srv	*next;
	char	*name;
	u32	path;
	u32	perm;
	Chan	*chan;		/* what's posted; nil until the number is written */
};

static struct {
	QLock	l;
	Srv	*list;		/* newest first */
	int	n;
	u32	nextpath;
} srvs = {.nextpath = 1};

static char srvname[Maxelem+1];		/* a Dir's name, which must outlast srvgen (nothing waits between: the big lock, and dirout) */

static Srv*
srvbypath(u64 path)
{
	Srv *s;

	for(s = srvs.list; s != nil; s = s->next)
		if(s->path == path)
			return s;
	return nil;
}

/*
 * The name of a post holding c, as #s/name, for /proc/n/ns to print a
 * mount as the command that makes it again: what was mounted is the
 * pipe's end, whose own name opens a new pipe. 0 if nothing posts it.
 */
int
srvpostname(Chan *c, char *buf, int n)
{
	Srv *s;

	qlock(&srvs.l);
	for(s = srvs.list; s != nil && s->chan != c; s = s->next)
		;
	if(s != nil)
		snprint(buf, n, "#s/%s", s->name);
	qunlock(&srvs.l);
	return s != nil;
}

static void
srvdir(Chan *c, Srv *s, Dir *dp)
{
	Qid q;

	q.path = s->path;
	q.vers = 0;
	q.type = QTFILE;
	kstrcpy(srvname, s->name, sizeof srvname);
	devdir(c, q, srvname, 0, eve, s->perm, dp);
}

static int
srvgen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	Srv *s;
	Qid q;
	int r;

	USED(tab);
	USED(ntab);
	if(i == DEVDOTDOT){
		q.path = 0;
		q.vers = 0;
		q.type = QTDIR;
		devdir(c, q, ".", 0, eve, DMDIR|0777, dp);
		return 1;
	}
	r = -1;
	qlock(&srvs.l);
	if(!(c->qid.type & QTDIR)){
		s = srvbypath(c->qid.path);
		if(s != nil && i == 0){
			srvdir(c, s, dp);
			r = 1;
		}
	}else if(name != nil){
		for(s = srvs.list; s != nil; s = s->next)
			if(strcmp(s->name, name) == 0){
				srvdir(c, s, dp);
				r = 1;
				break;
			}
	}else{
		for(s = srvs.list; s != nil && i > 0; s = s->next)
			i--;
		if(s != nil){
			srvdir(c, s, dp);
			r = 1;
		}
	}
	qunlock(&srvs.l);
	return r;
}

static Chan*
srvattach(char *spec)
{
	return devattach('s', spec);
}

static Chan*
srvwalk(Chan *c, char *name)
{
	return devwalk(c, name, nil, 0, srvgen);
}

static int
srvstat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, nil, 0, srvgen);
}

/*
 * Opening a post gives what was posted, if it was opened for as much and
 * the post's owner bits allow it;
 * an existing post can't be opened OTRUNC, which is what creating it
 * again does, so one server can't take another's name by accident.
 */
static Chan*
srvopen(Chan *c, int omode)
{
	static u32 want[] = {[OREAD] = 0400, [OWRITE] = 0200, [ORDWR] = 0600};
	Srv *s;
	Chan *pc;
	int mode;

	if(c->qid.type & QTDIR)
		return devopen(c, omode, nil, 0, srvgen);
	mode = openmode(omode);
	qlock(&srvs.l);
	s = srvbypath(c->qid.path);
	if(s == nil){
		qunlock(&srvs.l);
		error(Enonexist);
	}
	if(omode & OTRUNC){
		qunlock(&srvs.l);
		error(Eexist);
	}
	pc = s->chan;
	if(pc == nil){
		qunlock(&srvs.l);
		error("post not ready: nothing written to it yet");
	}
	if((mode != pc->mode && pc->mode != ORDWR) || (s->perm & want[mode]) != want[mode]){
		qunlock(&srvs.l);
		error(Eperm);
	}
	incref(&pc->ref);
	qunlock(&srvs.l);
	cclose(c);
	return pc;
}

static void
srvcreate(Chan *c, char *name, int omode, u32 perm)
{
	Srv *s;

	if(perm & DMDIR)
		error(Eperm);
	if(strlen(name) > Maxelem)
		error(Etoolong);
	s = malloc(sizeof *s);
	if(s == nil)
		error(Enomem);
	if(waserror()){
		free(s->name);
		free(s);
		nexterror();
	}
	s->name = kstrdup(name);
	s->perm = perm & 0666;
	qlock(&srvs.l);
	for(Srv *t = srvs.list; t != nil; t = t->next)
		if(strcmp(t->name, name) == 0){
			qunlock(&srvs.l);
			error(Eexist);
		}
	if(srvs.n >= Maxsrv){
		qunlock(&srvs.l);
		errorf("#s: %d posts already", Maxsrv);
	}
	s->path = srvs.nextpath++;
	s->next = srvs.list;
	srvs.list = s;
	srvs.n++;
	qunlock(&srvs.l);
	poperror();
	c->qid.path = s->path;
	c->qid.vers = 0;
	c->qid.type = QTFILE;
	c->mode = openmode(omode);
	c->flag |= COPEN;
	c->offset = 0;
}

static void
srvclose(Chan *c)
{
	USED(c);
}

static long
srvread(Chan *c, void *buf, long n, vlong off)
{
	USED(off);
	if(c->qid.type & QTDIR)
		return devdirread(c, buf, n, nil, 0, srvgen);
	USED(buf);
	USED(n);
	return 0;	/* the post itself, still being written: nothing to read */
}

/* the file descriptor to post, as a decimal number */
static long
srvwrite(Chan *c, void *buf, long n, vlong off)
{
	char num[Fdmax+1];
	Srv *s;
	Chan *pc;
	int fd;

	USED(off);
	if(c->qid.type & QTDIR)
		error(Eisdir);
	if(n > Fdmax)
		error(Ebadarg);
	memmove(num, buf, n);
	num[n] = 0;
	if(num[0] < '0' || num[0] > '9')
		error(Ebadarg);
	fd = 0;
	for(char *p = num; *p != 0 && *p != '\n'; p++){
		if(*p < '0' || *p > '9' || fd > Maxfd)
			error(Ebadarg);
		fd = fd*10 + (*p - '0');
	}
	pc = fdtochan(fd, -1);
	if(pc->type == c->type){
		cclose(pc);
		error("can't post a post");
	}
	qlock(&srvs.l);
	s = srvbypath(c->qid.path);
	if(s == nil || s->chan != nil){
		qunlock(&srvs.l);
		cclose(pc);
		error(s == nil ? Enonexist : "already posted");
	}
	s->chan = pc;
	qunlock(&srvs.l);
	return n;
}

static void
srvremove(Chan *c)
{
	Srv *s, **l;

	qlock(&srvs.l);
	for(l = &srvs.list; (s = *l) != nil; l = &s->next)
		if(s->path == c->qid.path)
			break;
	if(s == nil){
		qunlock(&srvs.l);
		error(Enonexist);
	}
	*l = s->next;
	srvs.n--;
	qunlock(&srvs.l);
	cclose(s->chan);
	free(s->name);
	free(s);
}

Dev srvdevtab = {
	.dc = 's',
	.name = "srv",
	.attach = srvattach,
	.walk = srvwalk,
	.stat = srvstat,
	.open = srvopen,
	.create = srvcreate,
	.close = srvclose,
	.read = srvread,
	.write = srvwrite,
	.remove = srvremove,
	.wstat = devwstat,
};
