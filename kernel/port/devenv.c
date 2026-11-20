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
 * A variable's qid path is a number its group hands out as variables are
 * made, so a file stays reading and writing its own variable even after
 * another with the same name has replaced it. The root is path 0, which
 * no variable can be.
 */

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

/* a new variable in eg, copying name and val (both NUL-terminated) */
static Env*
envadd(Egrp *eg, char *name, char *val)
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
	v = kstrdup(val);
	poperror();
	e->name = n;
	e->val = v;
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
	Env *e;

	eg = newegrp();
	if(waserror()){
		closeegrp(eg);
		nexterror();
	}
	/* one CPU runs the kernel: no other process can change old while we copy it */
	for(e = old->ent; e != nil; e = e->next)
		envadd(eg, e->name, e->val);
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

/* replace e's value with the n bytes a points at (a NUL is added) */
static void
envput(Env *e, void *a, long n)
{
	char *v;

	v = malloc(n + 1);
	if(v == nil)
		error(Enomem);
	memmove(v, a, n);
	v[n] = 0;
	free(e->val);
	e->val = v;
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
		devdir(c, c->qid, e->name, strlen(e->val), eve, 0666, dp);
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
		devdir(c, q, e->name, strlen(e->val), eve, 0666, dp);
		return 1;
	}
	e = envnth(eg, i);
	if(e == nil)
		return -1;
	q.vers = 0;
	q.type = QTFILE;
	q.path = e->id;
	devdir(c, q, e->name, strlen(e->val), eve, 0666, dp);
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
		envput(e, "", 0);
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
	e = envadd(eg, name, "");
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
	Env *e;

	if(c->qid.type & QTDIR)
		return devdirread(c, buf, n, nil, 0, envgen);
	e = envbyid(up->egrp, c->qid.path);
	if(e == nil)
		return 0;
	return readstr(off, buf, n, e->val);
}

static long
envwrite(Chan *c, void *buf, long n, vlong off)
{
	Env *e;

	USED(off);
	if(c->qid.type & QTDIR)
		error(Eisdir);
	e = envbyid(up->egrp, c->qid.path);
	if(e == nil)
		error(Enonexist);
	envput(e, buf, n);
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