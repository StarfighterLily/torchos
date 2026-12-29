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
	cclose(c->mroot);
	putmhead(c->umh);
	urfree(c->ur);
	free(c->name);
	free(c->spec);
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
	int big;

	if(c == nil || decref(&c->ref) > 0)
		return;
	big = up->big;
	if(!big)
		biglock();	/* a pipe's read or write had the last reference: the file was closed meanwhile */
	if(!waserror()){
		if(c->flag & CRCLOSE)
			devtab[c->type]->remove(c);
		else
			devtab[c->type]->close(c);
		poperror();
	}
	chanfree(c);
	if(!big)
		bigunlock();
}

/* a copy of c, not open, that can be walked or opened without changing c */
Chan*
cclone(Chan *c)
{
	Chan *nc;

	nc = devtab[c->type]->walk(c, nil);
	if(nc == nil)
		error(Enonexist);
	nc->flag &= ~(COPEN|CRCLOSE|CCEXEC|CMSG);
	nc->offset = 0;
	nc->dri = 0;
	nc->ur = nil;
	if(c->mtpt != nil)
		incref(&c->mtpt->ref);
	nc->mtpt = c->mtpt;
	if(c->mroot != nil)
		incref(&c->mroot->ref);
	nc->mroot = c->mroot;
	if(c->umh != nil)
		incref(&c->umh->ref);
	nc->umh = c->umh;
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

/* a device's walk from c, and the new Chan's fields that aren't the device's */
static Chan*
devwalk1(Chan *c, char *elem)
{
	Chan *nc, *mr;

	mr = nil;
	if(c->umh != nil)
		nc = unionwalk(c, elem, &mr);
	else{
		nc = devtab[c->type]->walk(c, elem);
		mr = c->mroot;
		if(mr != nil)
			incref(&mr->ref);
	}
	if(nc == nil){
		cclose(mr);
		return nil;
	}
	nc->flag = 0;
	nc->offset = 0;
	nc->dri = 0;
	nc->name = nil;
	nc->umh = nil;
	nc->ur = nil;
	nc->mroot = mr;
	nc->mtpt = c->mtpt;
	if(nc->mtpt != nil)
		incref(&nc->mtpt->ref);
	return nc;
}

/*
 * One step of a walk: a new Chan, or nil if c has no such name; c is left
 * as it was. From a mount's root, the step is taken in each member of its
 * union in turn. .. at a mount's root is .. of what it's mounted on, and
 * .. arriving back at the member a Chan came in through (mroot) gives the
 * mount point with what is mounted there now: the mount the walk crossed
 * is climbed back out of even if it has gone since, so .. never reaches
 * above what was bound. .. arriving at / gives / with what's bound on it.
 */
static Chan*
walk2(Chan *c, char *elem, int mount)
{
	Chan *volatile nc;
	Chan *cov;

	if(!(c->qid.type & QTDIR))
		error(Enotdir);
	if(strcmp(elem, "..") != 0){
		nc = devwalk1(c, elem);
		return nc != nil && mount ? domount(nc) : nc;
	}
	if(c->umh != nil)
		return walk1(c->mtpt, "..");
	nc = devwalk1(c, "..");
	if(nc == nil)
		return nil;
	if(nc->mtpt != nil && nc->mroot != nil && eqchan(nc, nc->mroot)){
		if(waserror()){
			cclose(nc);
			nexterror();
		}
		cov = cclone(nc->mtpt);
		poperror();
		cclose(nc);
		return domount(cov);
	}
	if(nc->mtpt == nil && up->slash != nil && eqchan(nc, up->slash))
		return domount(nc);
	return nc;
}

Chan*
walk1(Chan *c, char *elem)
{
	return walk2(c, elem, 1);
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
 * Turn a name into a Chan, as amode asks: Aaccess walks to it; Amount
 * walks to it but not into what's mounted on it (the file bind, mount
 * and unmount name as old, which a dead server mounted there mustn't
 * stop); Aopen opens it with omode; Acreate makes it with perm and opens it (an existing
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
		if(!devallowed(up, dc))
			error(Enoattach);
		c = devtab[t]->attach(elem);
		snprint(nbuf, Maxpath+1, "#%c%s", dc, elem);
		p = e;
	}else{
		c = *p == '/' ? up->slash : up->dot;
		if(c == nil)
			error(Enonexist);
		incref(&c->ref);
		kstrcpy(nbuf, c->name != nil ? c->name : "/", Maxpath+1);
		if(*p == '/' && !(amode == Amount && lastelem(p))){
			/* something bound at / itself */
			nc = c;
			c = nil;
			c = domount(nc);
		}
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
		nc = walk2(c, elem, !(amode == Amount && lastelem(p)));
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
	case Amount:
		break;
	case Aopen:
		if(c->ref.ref > 1){
			nc = cclone(c);
			cclose(c);
			c = nc;
		}
		nc = c;
		c = devtab[c->type]->open(c, omode & ~(OCEXEC|ORCLOSE));
		if(c != nc){
			/* an open file the device handed back (a post in #s, #d's /fd/N): shared, so left as it is */
			poperror();
			free(nbuf);
			return c;
		}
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
			if(c != nc){
				/* as in Aopen: a shared open file (/fd/N), left as it is */
				poperror();
				free(nbuf);
				return c;
			}
		}else if(c->umh != nil){
			/* a mount's root: in the member bound to take creates */
			nc = createdir(c);
			cclose(c);
			c = nc;
			devtab[c->type]->create(c, elem, omode & ~(OCEXEC|ORCLOSE|OEXCL), perm);
			addname(nbuf, elem);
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
		if(c->umh != nil)
			error(Eismtpt);		/* it would remove what's bound there, not the name */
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
