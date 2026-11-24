#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * Namespaces (docs/files.md, "Namespaces"), Plan 9's: a Pgrp is a list of
 * mount points, each covering one file (by device and qid) with a union
 * of members. A walk that reaches a covered file carries on in the union
 * (domount), trying each member in turn for the next name (unionwalk); a
 * read of the union's root reads each member's entries, a name once
 * (unionread); a create goes to the first member bound with MCREATE
 * (createdir), and to none if no member was.
 *
 * Unions are never changed once made. bind and unmount, one at a time per
 * namespace (Pgrp.ql), build the new union and swap it in under the mount
 * point's lock, so a walk holds a union while it waits on a device without
 * holding any lock, and sees one state of it.
 *
 * Binding at a file that isn't covered yet with MBEFORE or MAFTER makes the
 * file itself the union's first member (Plan 9's), so bind -a '#m' /dev
 * gives /dev's own entries and #m's. Binding a union copies its members.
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

Union*
getunion(Mhead *mh)
{
	Union *u;

	ilock(&mh->l);
	u = mh->u;
	if(u != nil)
		incref(&u->ref);
	iunlock(&mh->l);
	return u;
}

void
putunion(Union *u)
{
	if(u == nil || decref(&u->ref) > 0)
		return;
	for(int i = 0; i < u->n; i++)
		cclose(u->member[i].to);
	free(u);
}

void
putmhead(Mhead *mh)
{
	if(mh == nil || decref(&mh->ref) > 0)
		return;
	putunion(mh->u);
	cclose(mh->from);
	free(mh);
}

static Union*
newunion(int n)
{
	Union *u;

	u = malloc(sizeof *u + n * sizeof u->member[0]);
	if(u == nil)
		error(Enomem);
	u->ref.ref = 1;
	u->n = 0;		/* counts up as members go in, so putunion frees a half-made one */
	return u;
}

static void
addmember(Union *u, Chan *c, int flag)
{
	incref(&c->ref);
	u->member[u->n].to = c;
	u->member[u->n].flag = flag & MCREATE;
	u->n++;
}

/* a copy of the mount table, for rfork(RFNAMEG): new mount points sharing the unions */
Pgrp*
duppgrp(Pgrp *old)
{
	Pgrp *pg;
	Mhead *mh, *n, **l;

	pg = newpgrp();
	qlock(&old->ql);
	l = &pg->mnt;
	for(mh = old->mnt; mh != nil; mh = mh->next){
		n = malloc(sizeof *n);
		if(n == nil){
			qunlock(&old->ql);
			closepgrp(pg);
			error(Enomem);
		}
		n->ref.ref = 1;
		incref(&mh->from->ref);
		n->from = mh->from;
		n->u = getunion(mh);
		*l = n;
		l = &n->next;
	}
	pg->nmount = old->nmount;
	qunlock(&old->ql);
	return pg;
}

void
closepgrp(Pgrp *pg)
{
	Mhead *mh;
	Union *u;

	if(pg == nil || decref(&pg->ref) > 0)
		return;
	while((mh = pg->mnt) != nil){
		pg->mnt = mh->next;
		ilock(&mh->l);
		u = mh->u;
		mh->u = nil;	/* a Chan still inside it walks what it is itself */
		iunlock(&mh->l);
		putunion(u);
		putmhead(mh);
	}
	free(pg);
}

/* the mount point covering c in up's namespace, with a reference, or nil */
static Mhead*
findmount(Chan *c)
{
	Pgrp *pg;
	Mhead *mh;

	pg = up->pgrp;
	if(pg == nil)
		return nil;
	ilock(&pg->l);
	for(mh = pg->mnt; mh != nil; mh = mh->next)
		if(eqchan(mh->from, c)){
			incref(&mh->ref);
			break;
		}
	iunlock(&pg->l);
	return mh;
}

/*
 * c, or the root of what's mounted on it: a copy of the union's first
 * member that keeps the mount point (umh) and what it covers (mtpt). Our
 * reference to c moves to mtpt.
 */
Chan*
domount(Chan *c)
{
	Mhead *mh;
	Union *u;
	Chan *nc;

	mh = findmount(c);
	if(mh == nil)
		return c;
	u = getunion(mh);
	if(u == nil){
		putmhead(mh);
		return c;
	}
	if(waserror()){
		putunion(u);
		putmhead(mh);
		cclose(c);
		nexterror();
	}
	nc = cclone(u->member[0].to);
	poperror();
	putunion(u);
	cclose(nc->mtpt);
	nc->mtpt = c;
	cclose(nc->mroot);
	nc->mroot = nil;	/* .. from a mount's root goes by umh */
	putmhead(nc->umh);
	nc->umh = mh;		/* findmount's reference */
	return nc;
}

/* c with no mount of its own: where a walk from an unmounted union's root came in */
static Chan*
plainchan(Chan *c)
{
	Chan *nc;

	nc = cclone(c);
	putmhead(nc->umh);
	nc->umh = nil;
	cclose(nc->mtpt);
	nc->mtpt = nil;
	cclose(nc->mroot);
	nc->mroot = nil;
	return nc;
}

/*
 * A walk from a mount's root c: the first member that has the name gives
 * the file, and *mroot (with a reference) is that member, for ...
 */
Chan*
unionwalk(Chan *c, char *elem, Chan **mroot)
{
	Union *u;
	Chan *nc, *mr;

	*mroot = nil;
	u = getunion(c->umh);
	if(u == nil){
		/* unmounted since: what c is itself */
		nc = devtab[c->type]->walk(c, elem);
		if(nc != nil){
			if(waserror()){
				cclose(nc);
				nexterror();
			}
			*mroot = plainchan(c);
			poperror();
		}
		return nc;
	}
	if(waserror()){
		putunion(u);
		nexterror();
	}
	nc = nil;
	mr = nil;
	for(int i = 0; i < u->n && nc == nil; i++){
		mr = u->member[i].to;
		nc = devtab[mr->type]->walk(mr, elem);
	}
	poperror();
	if(nc != nil){
		incref(&mr->ref);
		*mroot = mr;
	}
	putunion(u);
	return nc;
}

/* where a file created in the mount's root c goes: a copy of the first MCREATE member */
Chan*
createdir(Chan *c)
{
	Union *u;
	Chan *nc;

	u = getunion(c->umh);
	if(u == nil){
		/* unmounted since: in c itself, a copy (c may be the current directory) that's no mount's root */
		nc = plainchan(c);
		nc->mtpt = c->mtpt;
		if(nc->mtpt != nil)
			incref(&nc->mtpt->ref);
		return nc;
	}
	if(waserror()){
		putunion(u);
		nexterror();
	}
	nc = nil;
	for(int i = 0; i < u->n; i++)
		if(u->member[i].flag & MCREATE){
			nc = cclone(u->member[i].to);
			break;
		}
	if(nc == nil)
		error(Enocreate);
	poperror();
	putunion(u);
	cclose(nc->mtpt);
	nc->mtpt = c->mtpt;
	if(nc->mtpt != nil)
		incref(&nc->mtpt->ref);
	cclose(nc->mroot);
	nc->mroot = nil;	/* it becomes the file created, which nothing walks from */
	return nc;
}

void
urfree(Uread *ur)
{
	if(ur == nil)
		return;
	cclose(ur->c);
	putunion(ur->u);
	free(ur->seen);
	free(ur);
}

/* back to the first entry of the first member */
void
unionrewind(Chan *c)
{
	Uread *ur;

	qlock(&c->umq);
	ur = c->ur;
	if(ur != nil){
		cclose(ur->c);
		ur->c = nil;
		putunion(ur->u);
		ur->u = nil;
		ur->i = 0;
		ur->nseen = 0;
	}
	qunlock(&c->umq);
}

static int
seen(Uread *ur, char *name, int n)
{
	char *p, *e;

	e = ur->seen + ur->nseen;
	for(p = ur->seen; p < e; p += strlen(p) + 1)
		if((int)strlen(p) == n && memcmp(p, name, n) == 0)
			return 1;
	return 0;
}

static void
addseen(Uread *ur, char *name, int n)
{
	char *s;
	usize sz;

	if(ur->nseen + n + 1 > ur->maxseen){
		sz = ur->maxseen * 2 + n + 1 + 256;
		s = malloc(sz);
		if(s == nil)
			error(Enomem);
		memmove(s, ur->seen, ur->nseen);
		free(ur->seen);
		ur->seen = s;
		ur->maxseen = sz;
	}
	memmove(ur->seen + ur->nseen, name, n);
	ur->nseen += n;
	ur->seen[ur->nseen++] = 0;
}

enum {
	Statnameoff = 41,	/* where a stat record keeps its name's length (9P2000): size type dev qid mode atime mtime length */
	Unionbuf = 8192,	/* at most this of a member's directory at a time */
};

static long
unionread1(Chan *c, void *buf, long n, vlong off)
{
	Uread *ur;
	Mount *mp;
	uchar *kbuf, *p;
	Chan *mc;
	long r, k;
	int sz, nl;

	if(c->ur == nil){
		c->ur = malloc(sizeof *c->ur);
		if(c->ur == nil)
			error(Enomem);
	}
	ur = c->ur;
	if(ur->u == nil && ur->i == 0){
		ur->u = getunion(c->umh);
		if(ur->u == nil)
			return devtab[c->type]->read(c, buf, n, off);	/* unmounted: c's own entries */
	}
	if(ur->u == nil)
		return 0;
	if(n > Unionbuf)
		n = Unionbuf;
	kbuf = malloc(n);
	if(kbuf == nil)
		error(Enomem);
	if(waserror()){
		free(kbuf);
		nexterror();
	}
	k = 0;
	while(k == 0 && ur->i < ur->u->n){
		if(ur->c == nil){
			mp = &ur->u->member[ur->i];
			mc = cclone(mp->to);
			if(waserror()){
				cclose(mc);
				nexterror();
			}
			mc = devtab[mc->type]->open(mc, OREAD);
			poperror();
			ur->c = mc;
		}
		r = devtab[ur->c->type]->read(ur->c, kbuf, n, ur->c->offset);
		if(r <= 0){
			cclose(ur->c);
			ur->c = nil;
			ur->i++;
			continue;
		}
		if(r > n)
			error(Ebadstat);
		ur->c->offset += r;
		for(p = kbuf; p < kbuf + r; p += sz){
			if(kbuf + r - p < STATFIXLEN)
				error(Ebadstat);
			sz = (p[0] | p[1]<<8) + 2;
			nl = p[Statnameoff] | p[Statnameoff+1]<<8;
			if(sz < STATFIXLEN || sz > kbuf + r - p || Statnameoff + 2 + nl > sz)
				error(Ebadstat);
			if(ur->u->n > 1){
				if(seen(ur, (char*)p + Statnameoff + 2, nl))
					continue;
				addseen(ur, (char*)p + Statnameoff + 2, nl);
			}
			memmove((uchar*)buf + k, p, sz);
			k += sz;
		}
	}
	poperror();
	free(kbuf);
	return k;
}

/*
 * Read the union directory c: each member opened in turn and its entries
 * passed on, but for names an earlier member already gave. Each read
 * gives whole stat records, as a device's does. Processes sharing c (a
 * dup, a fork) read it one at a time. A member's record that isn't one
 * (a server's) ends the read with an error rather than being passed on.
 */
long
unionread(Chan *c, void *buf, long n, vlong off)
{
	long r;

	qlock(&c->umq);
	if(waserror()){
		qunlock(&c->umq);
		nexterror();
	}
	r = unionread1(c, buf, n, off);
	poperror();
	qunlock(&c->umq);
	return r;
}

/*
 * bind's work: new appears at old as flag says. old may be named by the
 * root of what's already mounted there (namec walks into it), whose mtpt
 * is the file covered.
 */
void
cmount(Chan *new, Chan *old, int flag)
{
	Pgrp *pg;
	Mhead *mh, *x, **l;
	Union *volatile u, *volatile nu;
	Union *ou;
	Chan *from;
	int order, k, n0, nold;

	order = flag & MORDER;
	from = old->umh != nil ? old->mtpt : old;
	if((new->qid.type & QTDIR) != (from->qid.type & QTDIR))
		error(Emount);
	if(order != MREPL && !(from->qid.type & QTDIR))
		error(Emount);
	pg = up->pgrp;
	u = nil;
	nu = nil;
	qlock(&pg->ql);
	if(waserror()){
		qunlock(&pg->ql);
		putunion(nu);
		putunion(u);
		nexterror();
	}
	for(x = pg->mnt; x != nil; x = x->next)
		if(eqchan(x->from, from))
			break;
	ou = x != nil ? x->u : nil;	/* stable: only bind and unmount change it, and they hold ql */
	nold = ou != nil ? ou->n : 0;
	if(new->umh != nil)
		nu = getunion(new->umh);
	k = nu != nil ? nu->n : 1;
	n0 = order == MREPL ? 0 : ou != nil ? ou->n : 1;
	if(pg->nmount - nold + n0 + k > Maxmount)
		error(Emountfull);
	u = newunion(n0 + k);
	if(order == MAFTER){
		if(ou != nil)
			for(int i = 0; i < ou->n; i++)
				addmember(u, ou->member[i].to, ou->member[i].flag);
		else
			addmember(u, from, 0);
	}
	if(nu != nil)
		for(int i = 0; i < nu->n; i++)
			addmember(u, nu->member[i].to, nu->member[i].flag | (i == 0 ? flag : 0));
	else
		addmember(u, new, flag);
	if(order == MBEFORE){
		if(ou != nil)
			for(int i = 0; i < ou->n; i++)
				addmember(u, ou->member[i].to, ou->member[i].flag);
		else
			addmember(u, from, 0);
	}
	if(x == nil){
		mh = malloc(sizeof *mh);
		if(mh == nil)
			error(Enomem);
		mh->ref.ref = 1;
		incref(&from->ref);
		mh->from = from;
		mh->u = u;
		ilock(&pg->l);
		for(l = &pg->mnt; *l != nil; l = &(*l)->next)
			;
		*l = mh;
		iunlock(&pg->l);
	}else{
		ilock(&x->l);
		x->u = u;
		iunlock(&x->l);
	}
	pg->nmount += u->n - nold;
	poperror();
	qunlock(&pg->ql);
	putunion(nu);
	if(x != nil)
		putunion(ou);
}

/* take new out of old's union, or everything at old if new is nil */
void
cunmount(Chan *new, Chan *old)
{
	Pgrp *pg;
	Mhead *x, **l;
	Union *volatile u;
	Union *ou;
	Chan *from;
	int k;

	if(up->nomount)
		error(Enoattach);	/* it would widen the namespace: what was covered comes back */
	from = old->umh != nil ? old->mtpt : old;
	pg = up->pgrp;
	u = nil;
	qlock(&pg->ql);
	if(waserror()){
		qunlock(&pg->ql);
		putunion(u);
		nexterror();
	}
	for(l = &pg->mnt; (x = *l) != nil; l = &x->next)
		if(eqchan(x->from, from))
			break;
	if(x == nil)
		error(Eunmount);
	ou = x->u;
	k = 0;
	if(new != nil){
		for(int i = 0; i < ou->n; i++)
			if(eqchan(ou->member[i].to, new))
				k++;
		if(k == 0)
			error(Eunmount);
	}
	if(new == nil || k == ou->n){
		/* nothing left: the mount point goes */
		ilock(&pg->l);
		*l = x->next;
		iunlock(&pg->l);
		ilock(&x->l);
		x->u = nil;
		iunlock(&x->l);
		pg->nmount -= ou->n;
		poperror();
		qunlock(&pg->ql);
		putunion(ou);
		putmhead(x);
		return;
	}
	u = newunion(ou->n - k);
	for(int i = 0; i < ou->n; i++)
		if(!eqchan(ou->member[i].to, new))
			addmember(u, ou->member[i].to, ou->member[i].flag);
	ilock(&x->l);
	x->u = u;
	iunlock(&x->l);
	pg->nmount -= k;
	poperror();
	qunlock(&pg->ql);
	putunion(ou);
}

int
kbind(char *new, char *old, int flag)
{
	Chan *volatile c0, *volatile c1;

	if((flag & ~(MORDER|MCREATE|MCACHE)) != 0 || (flag & MORDER) == MORDER)
		error(Ebadarg);
	c0 = c1 = nil;
	if(waserror()){
		cclose(c0);
		cclose(c1);
		nexterror();
	}
	c0 = namec(new, Aaccess, 0, 0);
	c1 = namec(old, Amount, 0, 0);
	cmount(c0, c1, flag);
	poperror();
	cclose(c0);
	cclose(c1);
	return 0;
}

/* bind's work for the root of what the 9P server on fd serves for spec */
int
kmount(int fd, int afd, char *old, int flag, char *spec)
{
	Chan *volatile c0, *volatile c1, *volatile ac;

	if((flag & ~(MORDER|MCREATE|MCACHE)) != 0 || (flag & MORDER) == MORDER)
		error(Ebadarg);
	if(afd != -1)
		error(Enotyet);		/* fauth: with the first server that wants it */
	if(!devallowed(up, 'M'))
		error(Enoattach);
	c0 = c1 = ac = nil;
	if(waserror()){
		cclose(c0);
		cclose(c1);
		cclose(ac);
		nexterror();
	}
	c0 = fdtochan(fd, -1);
	if(c0->mode != ORDWR || !(c0->flag & COPEN))
		error(Ebadusefd);	/* requests one way, replies the other */
	c1 = namec(old, Amount, 0, 0);
	ac = mntattach(c0, spec);
	cmount(ac, c1, flag);
	poperror();
	cclose(c0);
	cclose(c1);
	cclose(ac);
	return 0;
}

int
kunmount(char *new, char *old)
{
	Chan *volatile c0, *volatile c1;

	c0 = c1 = nil;
	if(waserror()){
		cclose(c0);
		cclose(c1);
		nexterror();
	}
	if(new != nil)
		c0 = namec(new, Aaccess, 0, 0);
	c1 = namec(old, Amount, 0, 0);
	cunmount(c0, c1);
	poperror();
	cclose(c0);
	cclose(c1);
	return 0;
}

/* s as rc would need it typed: quoted if it has anything rc would read as more than a word */
static char*
quote(char *s, char *buf, int n)
{
	char *p, *e;
	int q;

	q = *s == 0;
	for(p = s; *p != 0; p++)
		if(strchr(" \t\n#;&|^$=`'{}()<>*?[]", *p) != nil)
			q = 1;
	if(!q)
		return s;
	p = buf;
	e = buf + n - 3;	/* a doubled quote, the closing one and the 0 still fit */
	*p++ = '\'';
	for(; *s != 0 && p < e; s++){
		if(*s == '\'')
			*p++ = '\'';
		*p++ = *s;
	}
	*p++ = '\'';
	*p = 0;
	return buf;
}

static char*
chanpath(Chan *c)
{
	return c->name != nil ? c->name : "?";
}

/*
 * p's namespace as the binds that make it again, from the mount points
 * oldest first: the first member of each union bound (MREPL), the rest
 * added after it, so the order comes out the same. Each read gives the
 * text from off, made again; it's the same text while nothing is bound.
 */
long
nsread(Proc *p, char *buf, long n, vlong off)
{
	enum { Qmax = 2*Maxpath+3, Qspec = 2*Maxelem+3, Linemax = 2*Qmax + Qspec + 32, Nsbuf = 64*1024 };
	Pgrp *pg;
	Mhead *mh;
	Union *u;
	char *line, *qa, *qb, *qs, *kbuf, *opt, post[Maxpath+1];
	Chan *to;
	vlong pos;
	long got, len, a, b;

	ilock(&p->rlock);
	pg = p->pgrp;
	if(pg != nil)
		incref(&pg->ref);
	iunlock(&p->rlock);
	if(pg == nil)
		return 0;
	/* made in the kernel's memory, and copied out once unlocked: the copy may fault */
	if(n > Nsbuf)
		n = Nsbuf;
	line = malloc(Linemax + 2*Qmax + Qspec + n);
	if(line == nil){
		closepgrp(pg);
		error(Enomem);
	}
	kbuf = line + Linemax + 2*Qmax + Qspec;
	qa = line + Linemax;
	qb = qa + Qmax;
	qs = qb + Qmax;
	qlock(&pg->ql);
	pos = 0;
	got = 0;
	for(mh = pg->mnt; mh != nil && got < n; mh = mh->next){
		u = mh->u;
		for(int i = 0; i < u->n && got < n; i++){
			to = u->member[i].to;
			opt = i == 0 ? (u->member[i].flag & MCREATE ? "-c " : "") : (u->member[i].flag & MCREATE ? "-ac " : "-a ");
			if(to->spec != nil){
				/* a server's tree: the connection it came over (its post, if it has one), and the spec */
				if(!srvpostname(mntconn(to), post, sizeof post))
					kstrcpy(post, chanpath(mntconn(to)), sizeof post);
				snprint(line, Linemax, "mount %s%s %s%s%s\n", opt,
					quote(post, qa, Qmax), quote(chanpath(mh->from), qb, Qmax),
					to->spec[0] != 0 ? " " : "", to->spec[0] != 0 ? quote(to->spec, qs, Qspec) : "");
			}else
				snprint(line, Linemax, "bind %s%s %s\n", opt,
					quote(chanpath(to), qa, Qmax), quote(chanpath(mh->from), qb, Qmax));
			len = strlen(line);
			/* the part of this line in [off, off+n) */
			a = off > pos ? off - pos : 0;
			b = len;
			if(pos + b > off + n)
				b = off + n - pos;
			if(a < b){
				memmove(kbuf + got, line + a, b - a);
				got += b - a;
			}
			pos += len;
		}
	}
	qunlock(&pg->ql);
	closepgrp(pg);
	if(waserror()){
		free(line);
		nexterror();
	}
	memmove(buf, kbuf, got);
	poperror();
	free(line);
	return got;
}

int
devunmasked(Proc *p, Rune dc)
{
	return dc >= 128 || !(p->devmask[dc/64] & (1ULL << (dc%64)));
}

int
devallowed(Proc *p, Rune dc)
{
	return !p->nomount && devunmasked(p, dc);
}
