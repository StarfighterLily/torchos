#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * Channels and names (docs/files.md, "Channels", "Namespaces").
 *
 * namec turns a name into a Chan: it starts at a device's root (#x), the
 * process's root or its current directory, and walks one element at a
 * time. After each step the mount table is looked at: if something is
 * mounted on the exact file reached (the same device, tree and qid), the
 * walk carries on in what's mounted there. A Chan in a mounted tree keeps
 * the mount point it came in through (mtpt), so .. at the mounted tree's
 * root climbs back out the way the walk came, not by the spelling of the
 * name.
 *
 * Every walk makes a new Chan; nothing walks a Chan in place. A Chan is
 * shared by reference (a file descriptor, the root, the current
 * directory), so anything about to be changed (opened) is copied first if
 * anyone else holds it.
 */

long
incref(Ref *r)
{
	return __atomic_add_fetch(&r->ref, 1, __ATOMIC_ACQ_REL);
}

long
decref(Ref *r)
{
	long n;

	n = __atomic_sub_fetch(&r->ref, 1, __ATOMIC_ACQ_REL);
	if(n < 0)
		panic("decref: below zero");
	return n;
}

Chan*
newchan(void)
{
	Chan *c;

	c = malloc(sizeof *c);
	if(c == nil)
		error(Enomem);
	c->ref.ref = 1;
	return c;
}

char*
kstrdup(char *s)
{
	char *t;
	usize n;

	n = strlen(s) + 1;
	t = malloc(n);
	if(t == nil)
		error(Enomem);
	memmove(t, s, n);
	return t;
}

/* free a Chan whose device has finished with it: closed, or removed */
void
chanfree(Chan *c)
{
	cclose(c->mtpt);
	free(c->name);
	free(c);
}

/*
 * Drop a reference; the last closes the file. A device's close or remove
 * that fails is ignored here: there's no one left to tell. A Chan opened
 * ORCLOSE is removed instead, which closes it too.
 */
void
cclose(Chan *c)
{
	if(c == nil || decref(&c->ref) > 0)
		return;
	if(!waserror()){
		if(c->flag & CRCLOSE)
			devtab[c->type]->remove(c);
		else
			devtab[c->type]->close(c);
		poperror();
	}
	chanfree(c);
}

/* a copy of c, not open, that can be walked or opened without changing c */
Chan*
cclone(Chan *c)
{
	Chan *nc;

	nc = devtab[c->type]->walk(c, nil);
	if(nc == nil)
		error(Enonexist);
	nc->flag &= ~(COPEN|CRCLOSE|CCEXEC);
	nc->offset = 0;
	nc->dri = 0;
	if(c->mtpt != nil)
		incref(&c->mtpt->ref);
	nc->mtpt = c->mtpt;
	nc->name = nil;
	if(c->name != nil){
		if(waserror()){
			cclose(nc);
			nexterror();
		}
		nc->name = kstrdup(c->name);
		poperror();
	}
	return nc;
}

int
eqchan(Chan *a, Chan *b)
{
	return a->type == b->type && a->dev == b->dev && a->qid.path == b->qid.path;
}

/*
 * The namespace's mount table. A Pgrp is shared by every process that
 * didn't ask for a copy; the table is read under its lock.
 */
Pgrp*
newpgrp(void)
{
	Pgrp *pg;

	pg = malloc(sizeof *pg);
	if(pg == nil)
		error(Enomem);
	pg->ref.ref = 1;
	return pg;
}

/* a copy of the mount table, for rfork(RFNAMEG) */
Pgrp*
duppgrp(Pgrp *old)
{
	Pgrp *pg;
	Mount *mt, *n, **l;

	pg = newpgrp();
	l = &pg->mnt;
	ilock(&old->l);
	for(mt = old->mnt; mt != nil; mt = mt->next){
		n = malloc(sizeof *n);
		if(n == nil){
			iunlock(&old->l);
			closepgrp(pg);
			error(Enomem);
		}
		incref(&mt->from->ref);
		incref(&mt->to->ref);
		n->from = mt->from;
		n->to = mt->to;
		*l = n;
		l = &n->next;
	}
	iunlock(&old->l);
	return pg;
}

void
closepgrp(Pgrp *pg)
{
	Mount *mt;

	if(pg == nil || decref(&pg->ref) > 0)
		return;
	while((mt = pg->mnt) != nil){
		pg->mnt = mt->next;
		cclose(mt->from);
		cclose(mt->to);
		free(mt);
	}
	free(pg);
}

/* make to appear at from, replacing what was mounted there before */
void
cmount(Chan *to, Chan *from)
{
	Pgrp *pg;
	Mount *mt, *old;

	if((to->qid.type & QTDIR) != (from->qid.type & QTDIR))
		error("mount: a directory and a file");
	mt = malloc(sizeof *mt);
	if(mt == nil)
		error(Enomem);
	incref(&to->ref);
	incref(&from->ref);
	mt->to = to;
	mt->from = from;
	pg = up->pgrp;
	ilock(&pg->l);
	for(old = pg->mnt; old != nil; old = old->next)
		if(eqchan(old->from, from))
			break;
	if(old != nil){
		mt->to = old->to;
		old->to = to;
		mt->from = from;	/* the new from is the same file: drop it, and the old to, below */
	}else{
		mt->next = pg->mnt;
		pg->mnt = mt;
		mt = nil;
	}
	iunlock(&pg->l);
	if(mt != nil){
		cclose(mt->to);
		cclose(mt->from);
		free(mt);
	}
}

/* what's mounted on c, with a reference, or nil */
static Chan*
mounted(Chan *c)
{
	Pgrp *pg;
	Mount *mt;
	Chan *to;

	pg = up->pgrp;
	if(pg == nil)
		return nil;
	to = nil;
	ilock(&pg->l);
	for(mt = pg->mnt; mt != nil; mt = mt->next)
		if(eqchan(mt->from, c)){
			to = mt->to;
			incref(&to->ref);
			break;
		}
	iunlock(&pg->l);
	return to;
}

/* c, or the root of what's mounted on it; c is used up either way */
static Chan*
domount(Chan *c)
{
	Chan *to, *nc;

	to = mounted(c);
	if(to == nil)
		return c;
	if(waserror()){
		cclose(to);
		cclose(c);
		nexterror();
	}
	nc = cclone(to);
	poperror();
	cclose(to);
	cclose(nc->mtpt);
	nc->mtpt = c;		/* our reference to c moves here */
	return nc;
}

/* one step of a walk: a new Chan, or nil if c has no such name. c is left as it was */
static Chan*
walk1(Chan *c, char *elem)
{
	Chan *nc, *up1;

	if(!(c->qid.type & QTDIR))
		error(Enotdir);
	nc = devtab[c->type]->walk(c, elem);
	if(nc == nil)
		return nil;
	nc->flag = 0;
	nc->offset = 0;
	nc->dri = 0;
	nc->name = nil;
	nc->mtpt = nil;
	if(strcmp(elem, "..") == 0 && eqchan(nc, c) && c->mtpt != nil){
		/* the root of a mounted tree: .. of where it's mounted */
		cclose(nc);
		up1 = walk1(c->mtpt, "..");
		if(up1 == nil)
			error(Enonexist);
		return up1;
	}
	if(c->mtpt != nil){
		incref(&c->mtpt->ref);
		nc->mtpt = c->mtpt;
	}
	if(strcmp(elem, "..") == 0)
		return nc;
	return domount(nc);
}

/*
 * The name of where a walk got to, for fd2path: the name it started
 * from, with each element added, and .. taking one away.
 */
static void
addname(char *buf, char *elem)
{
	char *slash;
	usize n;

	if(strcmp(elem, "..") == 0){
		slash = nil;
		for(char *q = buf; *q != 0; q++)
			if(*q == '/')
				slash = q;
		if(slash == buf)
			buf[1] = 0;		/* "/a" to "/" */
		else if(slash != nil)
			*slash = 0;		/* "/a/b" to "/a", "#c/x" to "#c" */
		return;				/* "/" and "#c" stay */
	}
	n = strlen(buf);
	if(n > 0 && buf[n-1] != '/')
		buf[n++] = '/';
	memmove(buf + n, elem, strlen(elem) + 1);
}

/* is the next element the last? */
static int
lastelem(char *p)
{
	while(*p == '/')
		p++;
	return *p == 0;
}

/*
 * Turn a name into a Chan, as amode asks: Aaccess walks to it; Aopen opens
 * it with omode; Acreate makes it with perm and opens it (an existing
 * file is truncated, unless OEXCL); Aremove removes it.
 */
Chan*
namec(char *aname, int amode, int omode, u32 perm)
{
	char *name, *nbuf, *p, *e, elem[Maxelem+1];
	Chan *volatile c;
	Chan *nc;
	usize n;
	int t, dc;

	n = strlen(aname);
	if(n == 0)
		error(Enonexist);
	if(n > Maxpath)
		error(Etoolong);
	nbuf = malloc(2*(Maxpath+1) + 8);
	if(nbuf == nil)
		error(Enomem);
	name = nbuf + Maxpath + 1 + 8;
	memmove(name, aname, n+1);
	elem[0] = 0;
	c = nil;
	if(waserror()){
		cclose(c);
		free(nbuf);
		nexterror();
	}

	p = name;
	if(*p == '#'){
		/* #x or #xspec: a device's root */
		dc = (uchar)p[1];
		if(dc == 0 || dc >= 0x80)
			error(Enonexist);
		p += 2;
		e = p;
		while(*e != 0 && *e != '/')
			e++;
		if(e - p > Maxelem)
			error(Etoolong);
		memmove(elem, p, e - p);
		elem[e - p] = 0;
		t = devno(dc);
		if(t < 0)
			error(Enonexist);
		c = devtab[t]->attach(elem);
		snprint(nbuf, Maxpath+1, "#%c%s", dc, elem);
		p = e;
	}else{
		c = *p == '/' ? up->slash : up->dot;
		if(c == nil)
			error(Enonexist);
		incref(&c->ref);
		kstrcpy(nbuf, c->name != nil ? c->name : "/", Maxpath+1);
	}

	for(;;){
		while(*p == '/')
			p++;
		if(*p == 0)
			break;
		e = p;
		while(*e != 0 && *e != '/')
			e++;
		if(e - p > Maxelem)
			error(Etoolong);
		memmove(elem, p, e - p);
		elem[e - p] = 0;
		p = e;
		if(strcmp(elem, ".") == 0)
			continue;
		if(amode == Acreate && lastelem(p))
			break;
		nc = walk1(c, elem);
		if(nc == nil)
			error(Enonexist);
		cclose(c);
		c = nc;
		if(strlen(nbuf) + 1 + strlen(elem) > Maxpath)
			error(Etoolong);
		addname(nbuf, elem);
	}

	switch(amode){
	case Aaccess:
		break;
	case Aopen:
		if(c->ref.ref > 1){
			nc = cclone(c);
			cclose(c);
			c = nc;
		}
		c = devtab[c->type]->open(c, omode & ~(OCEXEC|ORCLOSE));
		if(omode & OCEXEC)
			c->flag |= CCEXEC;
		if(omode & ORCLOSE)
			c->flag |= CRCLOSE;
		break;
	case Acreate:
		if(strcmp(elem, ".") == 0 || strcmp(elem, "..") == 0 || elem[0] == 0)
			error(Eexist);
		nc = walk1(c, elem);
		if(nc != nil){
			/* there already: open it, truncated (Plan 9's create) */
			if(omode & OEXCL){
				cclose(nc);
				error(Eexist);
			}
			cclose(c);
			c = nc;
			addname(nbuf, elem);
			c = devtab[c->type]->open(c, (omode | OTRUNC) & ~(OCEXEC|ORCLOSE|OEXCL));
		}else{
			if(c->ref.ref > 1){
				nc = cclone(c);
				cclose(c);
				c = nc;
			}
			devtab[c->type]->create(c, elem, omode & ~(OCEXEC|ORCLOSE|OEXCL), perm);
			addname(nbuf, elem);
		}
		if(omode & OCEXEC)
			c->flag |= CCEXEC;
		if(omode & ORCLOSE)
			c->flag |= CRCLOSE;
		break;
	case Aremove:
		if(c->ref.ref > 1){
			nc = cclone(c);
			cclose(c);
			c = nc;
		}
		break;
	}
	free(c->name);
	c->name = nil;
	c->name = kstrdup(nbuf);
	poperror();
	free(nbuf);
	return c;
}
