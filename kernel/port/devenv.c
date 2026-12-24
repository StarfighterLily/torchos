#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #e, the environment (docs/files.md, "Devices"): one file per variable
 * in the process's Egrp, read as its value, written (or created) to set
 * it, removed to delete it, and listed by the device's root. The group is
 * shared by default, copied by rfork(RFENVG), and clean with rfork(RFCENVG).
 *
 * A value is bytes, as a file's are: rc keeps a list's elements apart
 * with 0 bytes. A write goes at its offset, growing the value up to
 * Envmax; OTRUNC empties it.
 *
 * A variable's qid path is a number its group hands out as variables are
 * made, so a file stays reading and writing its own variable even after
 * another with the same name has replaced it. The root is path 0, which
 * no variable can be.
 */

enum {
	Envmax	= 64*1024,	/* the most one value holds (docs/files.md) */
};

Egrp*
newegrp(void)
{
	Egrp *eg;

	eg = malloc(sizeof *eg);
	if(eg == nil)
		error(Enomem);
	eg->ref.ref = 1;
	eg->ent = nil;
	eg->nextid = 1;
	return eg;
}

/* a new variable in eg, copying name (NUL-terminated) and the len bytes of val */
static Env*
envadd(Egrp *eg, char *name, char *val, long len)
{
	Env *e;
	char *n, *v;

	e = malloc(sizeof *e);
	if(e == nil)
		error(Enomem);
	n = nil;
	v = nil;
	if(waserror()){
		free(e);
		free(n);
		free(v);
		nexterror();
	}
	n = kstrdup(name);
	v = malloc(len > 0 ? len : 1);
	if(v == nil)
		error(Enomem);
	memmove(v, val, len);
	poperror();
	e->name = n;
	e->val = v;
	e->len = len;
	ilock(&eg->l);
	e->id = eg->nextid++;
	e->next = eg->ent;
	eg->ent = e;
	iunlock(&eg->l);
	return e;
}

Egrp*
dupegrp(Egrp *old)
{
	Egrp *eg;
	Env *e, *c, **l;

	eg = newegrp();
	if(waserror()){
		closeegrp(eg);
		nexterror();
	}
	/*
	 * The big lock is held, and nothing here waits: no other process can
	 * change old while we copy it. The copies keep their ids and their order, so a file open
	 * on a variable before rfork(RFENVG) is the same variable after.
	 */
	l = &eg->ent;
	for(e = old->ent; e != nil; e = e->next){
		c = envadd(eg, e->name, e->val, e->len);
		eg->ent = c->next;	/* envadd put it first: move it to the end */
		c->next = nil;
		c->id = e->id;
		*l = c;
		l = &c->next;
	}
	eg->nextid = old->nextid;
	poperror();
	return eg;
}

void
closeegrp(Egrp *eg)
{
	Env *e;

	if(eg == nil || decref(&eg->ref) > 0)
		return;
	while((e = eg->ent) != nil){
		eg->ent = e->next;
		free(e->name);
		free(e->val);
		free(e);
	}
	free(eg);
}

static Env*
envlookup(Egrp *eg, char *name)
{
	Env *e;

	ilock(&eg->l);
	for(e = eg->ent; e != nil; e = e->next)
		if(strcmp(e->name, name) == 0)
			break;
	iunlock(&eg->l);
	return e;
}

static Env*
envbyid(Egrp *eg, u32 id)
{
	Env *e;

	ilock(&eg->l);
	for(e = eg->ent; e != nil; e = e->next)
		if(e->id == id)
			break;
	iunlock(&eg->l);
	return e;
}

static Env*
envnth(Egrp *eg, int i)
{
	Env *e;

	ilock(&eg->l);
	for(e = eg->ent; e != nil; e = e->next)
		if(i-- == 0)
			break;
	iunlock(&eg->l);
	return e;
}

/* the n bytes at a into e's value at off, growing it if they go past its end */
static void
envput(Env *e, void *a, long n, vlong off)
{
	char *v;
	long len;

	if(off < 0 || off > Envmax || n > Envmax - off)
		error(Efbig);
	if(n == 0)
		return;		/* as in a file: writing nothing past the end doesn't move it */
	len = off + n > e->len ? off + n : e->len;
	if(len > e->len){
		v = malloc(len);
		if(v == nil)
			error(Enomem);
		memmove(v, e->val, e->len);
		memset(v + e->len, 0, len - e->len);	/* a write past the end leaves zeros between */
		free(e->val);
		e->val = v;
		e->len = len;
	}
	memmove(e->val + off, a, n);
}

/* nothing in e: its memory back, so a truncated 64 KB value doesn't hold on to it */
static void
envempty(Env *e)
{
	char *v;

	if((v = malloc(1)) == nil)
		error(Enomem);
	free(e->val);
	e->val = v;
	e->len = 0;
}

/*
 * envgen answers a name (walk), the i-th entry of a directory (read) or a
 * directory's parent (DEVDOTDOT) for the device's root and its files, as
 * dev.c's contract asks.
 */
static int
envgen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	Egrp *eg;
	Env *e;
	Qid q;

	USED(tab);
	USED(ntab);
	eg = up->egrp;

	if(i == DEVDOTDOT){
		/* the parent of everything is the root */
		q.vers = 0;
		q.type = QTDIR;
		q.path = 0;
		devdir(c, q, ".", 0, eve, DMDIR|0555, dp);
		return 1;
	}
	if((c->qid.type & QTDIR) == 0){
		/* a variable, reached by its id */
		e = envbyid(eg, c->qid.path);
		if(e == nil || i != 0)
			return -1;
		devdir(c, c->qid, e->name, e->len, eve, 0666, dp);
		return 1;
	}

	/* the root of #e: one file per variable */
	if(name != nil){
		e = envlookup(eg, name);
		if(e == nil)
			return -1;
		q.vers = 0;
		q.type = QTFILE;
		q.path = e->id;
		devdir(c, q, e->name, e->len, eve, 0666, dp);
		return 1;
	}
	e = envnth(eg, i);
	if(e == nil)
		return -1;
	q.vers = 0;
	q.type = QTFILE;
	q.path = e->id;
	devdir(c, q, e->name, e->len, eve, 0666, dp);
	return 1;
}

static Chan*
envattach(char *spec)
{
	return devattach('e', spec);
}

static Chan*
envwalk(Chan *c, char *name)
{
	return devwalk(c, name, nil, 0, envgen);
}

static int
envstat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, nil, 0, envgen);
}

static Chan*
envopen(Chan *c, int omode)
{
	c = devopen(c, omode, nil, 0, envgen);
	if(!(c->qid.type & QTDIR) && (omode & OTRUNC)){
		Env *e;
		e = envbyid(up->egrp, c->qid.path);
		if(e == nil)
			error(Enonexist);
		envempty(e);
	}
	return c;
}

static void
envcreate(Chan *c, char *name, int omode, u32 perm)
{
	Egrp *eg;
	Env *e;

	USED(perm);
	eg = up->egrp;
	e = envadd(eg, name, "", 0);
	c->qid.path = e->id;
	c->qid.vers = 0;
	c->qid.type = QTFILE;
	c->mode = openmode(omode);
	c->flag |= COPEN;
	c->offset = 0;
	c->dri = 0;
}

static void
envclose(Chan *c)
{
	USED(c);
}

static long
envread(Chan *c, void *buf, long n, vlong off)
{
	char *k;
	Env *e;

	if(c->qid.type & QTDIR)
		return devdirread(c, buf, n, nil, 0, envgen);
	e = envbyid(up->egrp, c->qid.path);
	if(e == nil || off >= e->len)
		return 0;
	if(n > e->len - off)
		n = e->len - off;
	/* by way of a copy: the user's memory may fault, and wait, and the variable go meanwhile */
	k = malloc(n);
	if(k == nil)
		error(Enomem);
	memmove(k, e->val + off, n);
	if(waserror()){
		free(k);
		nexterror();
	}
	memmove(buf, k, n);
	poperror();
	free(k);
	return n;
}

static long
envwrite(Chan *c, void *buf, long n, vlong off)
{
	char *k;
	Env *e;

	if(c->qid.type & QTDIR)
		error(Eisdir);
	if(off < 0 || off > Envmax || n > Envmax - off)
		error(Efbig);
	k = malloc(n);
	if(k == nil)
		error(Enomem);
	if(waserror()){
		free(k);
		nexterror();
	}
	memmove(k, buf, n);	/* before the variable is looked for, as in envread */
	e = envbyid(up->egrp, c->qid.path);
	if(e == nil)
		error(Enonexist);
	envput(e, k, n, off);
	poperror();
	free(k);
	return n;
}

static void
envremove(Chan *c)
{
	Egrp *eg;
	Env *e, **l;

	eg = up->egrp;
	ilock(&eg->l);
	for(l = &eg->ent; (e = *l) != nil; l = &e->next)
		if(e->id == c->qid.path){
			*l = e->next;
			iunlock(&eg->l);
			free(e->name);
			free(e->val);
			free(e);
			return;
		}
	iunlock(&eg->l);
	error(Enonexist);
}

Dev envdevtab = {
	.dc = 'e',
	.name = "env",
	.attach = envattach,
	.walk = envwalk,
	.stat = envstat,
	.open = envopen,
	.create = envcreate,
	.close = envclose,
	.read = envread,
	.write = envwrite,
	.remove = envremove,
	.wstat = devwstat,
};
