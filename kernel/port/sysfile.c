#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * The file calls (docs/abi.md), and the table of open files they share
 * (Fgrp). Each k* function takes pointers the kernel may use as they are:
 * its own, or a user program's once the system call has checked them.
 * Each fails by error().
 */

enum {
	Nfdinit	= 16,
	Statlenoff = 33,	/* where a stat record keeps the length */
};

Fgrp*
newfgrp(void)
{
	Fgrp *f;

	f = malloc(sizeof *f);
	if(f == nil)
		error(Enomem);
	f->fd = malloc(Nfdinit * sizeof f->fd[0]);
	if(f->fd == nil){
		free(f);
		error(Enomem);
	}
	f->ref.ref = 1;
	f->nfd = Nfdinit;
	f->maxfd = -1;
	return f;
}

Fgrp*
dupfgrp(Fgrp *old)
{
	Fgrp *f;
	Chan *c;

	f = newfgrp();
	ilock(&old->l);
	if(old->nfd > f->nfd){
		Chan **fd = malloc(old->nfd * sizeof fd[0]);
		if(fd == nil){
			iunlock(&old->l);
			closefgrp(f);
			error(Enomem);
		}
		free(f->fd);
		f->fd = fd;
		f->nfd = old->nfd;
	}
	for(int i = 0; i <= old->maxfd; i++)
		if((c = old->fd[i]) != nil){
			incref(&c->ref);
			f->fd[i] = c;
		}
	f->maxfd = old->maxfd;
	iunlock(&old->l);
	return f;
}

void
closefgrp(Fgrp *f)
{
	if(f == nil || decref(&f->ref) > 0)
		return;
	for(int i = 0; i <= f->maxfd; i++)
		cclose(f->fd[i]);
	free(f->fd);
	free(f);
}

/* make room for fd i; the lock is held, and is held again on return */
static int
growfd(Fgrp *f, int i)
{
	Chan **fd;
	int n;

	if(i < f->nfd)
		return 0;
	if(i >= Maxfd)
		return -1;
	n = f->nfd;
	while(n <= i)
		n *= 2;
	if(n > Maxfd)
		n = Maxfd;
	fd = malloc(n * sizeof fd[0]);
	if(fd == nil)
		return -1;
	memmove(fd, f->fd, f->nfd * sizeof fd[0]);
	free(f->fd);
	f->fd = fd;
	f->nfd = n;
	return 0;
}

/* the lowest free descriptor, now holding c (the caller's reference) */
int
newfd(Chan *c)
{
	Fgrp *f;
	int i;

	f = up->fgrp;
	ilock(&f->l);
	for(i = 0; i < f->nfd && f->fd[i] != nil; i++)
		;
	if(i >= up->fdlimit){
		iunlock(&f->l);
		errorf("limit fds %d reached", up->fdlimit);
	}
	if(growfd(f, i) < 0){
		iunlock(&f->l);
		error(Enomem);
	}
	f->fd[i] = c;
	if(i > f->maxfd)
		f->maxfd = i;
	iunlock(&f->l);
	return i;
}

/* the Chan open as fd, with a reference for the caller; mode, unless -1, is what it's to be used for */
Chan*
fdtochan(int fd, int mode)
{
	Fgrp *f;
	Chan *c;

	f = up->fgrp;
	ilock(&f->l);
	if(fd < 0 || fd > f->maxfd || (c = f->fd[fd]) == nil){
		iunlock(&f->l);
		error(Ebadfd);
	}
	incref(&c->ref);
	iunlock(&f->l);
	if(mode < 0)
		return c;
	if((mode == OREAD && c->mode == OWRITE) || (mode == OWRITE && c->mode == OREAD)){
		cclose(c);
		error(Ebadusefd);
	}
	return c;
}

int
kopen(char *name, int mode)
{
	Chan *c;
	int fd;

	openmode(mode);
	c = namec(name, Aopen, mode, 0);
	if(waserror()){
		cclose(c);
		nexterror();
	}
	fd = newfd(c);
	poperror();
	return fd;
}

int
kcreate(char *name, int mode, u32 perm)
{
	Chan *c;
	int fd;

	openmode(mode);
	c = namec(name, Acreate, mode, perm);
	if(waserror()){
		cclose(c);
		nexterror();
	}
	fd = newfd(c);
	poperror();
	return fd;
}

int
kclose(int fd)
{
	Fgrp *f;
	Chan *c;

	f = up->fgrp;
	ilock(&f->l);
	if(fd < 0 || fd > f->maxfd || (c = f->fd[fd]) == nil){
		iunlock(&f->l);
		error(Ebadfd);
	}
	f->fd[fd] = nil;
	while(f->maxfd >= 0 && f->fd[f->maxfd] == nil)
		f->maxfd--;
	iunlock(&f->l);
	cclose(c);
	return 0;
}

static long
rw(int fd, void *buf, long n, vlong off, int write)
{
	Chan *c;
	vlong o;
	long r;

	if(n < 0 || off < -1)
		error(Ebadarg);
	c = fdtochan(fd, write ? OWRITE : OREAD);
	if(waserror()){
		cclose(c);
		nexterror();
	}
	/* a directory, or a union of them, isn't read by its device alone */
	if(!up->big && (!devtab[c->type]->nobig || c->umh != nil || (c->qid.type & QTDIR)))
		biglock();
	o = off == -1 ? c->offset : off;
	if(c->qid.type & QTDIR){
		if(write)
			error(Eisdir);
		if(o == 0){
			c->dri = 0;	/* back to the first entry */
			unionrewind(c);
		}
	}
	if(write)
		r = devtab[c->type]->write(c, buf, n, o);
	else if(c->umh != nil && (c->qid.type & QTDIR))
		r = unionread(c, buf, n, o);
	else
		r = devtab[c->type]->read(c, buf, n, o);
	if(off == -1)
		c->offset += r;
	poperror();
	cclose(c);
	return r;
}

long
kpread(int fd, void *buf, long n, vlong off)
{
	return rw(fd, buf, n, off, 0);
}

long
kpwrite(int fd, void *buf, long n, vlong off)
{
	return rw(fd, buf, n, off, 1);
}

static vlong
statlen(uchar *d)
{
	vlong v;

	v = 0;
	for(int i = 7; i >= 0; i--)
		v = v << 8 | d[Statlenoff + i];
	return v;
}

vlong
chanlen(Chan *c)
{
	uchar buf[512];

	devtab[c->type]->stat(c, buf, sizeof buf);
	return statlen(buf);
}

/* *r = a+b, unless that's beyond a vlong: then 1 */
static int
addover(vlong a, vlong b, vlong *r)
{
	vlong max;

	max = ~0ULL >> 1;
	if(b > 0 ? a > max - b : a < -max - 1 - b)
		return 1;
	*r = a + b;
	return 0;
}

vlong
kseek(int fd, vlong off, int type)
{
	Chan *c;
	vlong o;

	c = fdtochan(fd, -1);
	if(waserror()){
		cclose(c);
		nexterror();
	}
	if((c->qid.type & QTDIR) && (off != 0 || type != 0))
		error(Eisdir);
	switch(type){
	case 0:
		o = off;
		break;
	case 1:
		if(addover(c->offset, off, &o))
			error(Ebadarg);
		break;
	case 2:
		if(addover(chanlen(c), off, &o))
			error(Ebadarg);
		break;
	default:
		error(Ebadarg);
	}
	if(o < 0)
		error(Ebadarg);
	c->offset = o;
	if(c->qid.type & QTDIR){
		c->dri = 0;
		unionrewind(c);
	}
	poperror();
	cclose(c);
	return o;
}

int
kstat(char *name, uchar *buf, int n)
{
	Chan *c;
	int r;

	c = namec(name, Aaccess, 0, 0);
	if(waserror()){
		cclose(c);
		nexterror();
	}
	r = devtab[c->type]->stat(c, buf, n);
	poperror();
	cclose(c);
	return r;
}

int
kfstat(int fd, uchar *buf, int n)
{
	Chan *c;
	int r;

	c = fdtochan(fd, -1);
	if(waserror()){
		cclose(c);
		nexterror();
	}
	r = devtab[c->type]->stat(c, buf, n);
	poperror();
	cclose(c);
	return r;
}

int
kdup(int old, int new)
{
	Fgrp *f;
	Chan *c, *oc;

	c = fdtochan(old, -1);
	if(new == -1){
		if(waserror()){
			cclose(c);
			nexterror();
		}
		new = newfd(c);
		poperror();
		return new;
	}
	if(new >= up->fdlimit){
		cclose(c);
		errorf("limit fds %d reached", up->fdlimit);
	}
	f = up->fgrp;
	ilock(&f->l);
	if(new < 0 || growfd(f, new) < 0){
		iunlock(&f->l);
		cclose(c);
		error(new < 0 ? Ebadfd : Enomem);
	}
	oc = f->fd[new];
	f->fd[new] = c;
	if(new > f->maxfd)
		f->maxfd = new;
	iunlock(&f->l);
	cclose(oc);
	return new;
}

int
kchdir(char *name)
{
	Chan *c, *old;

	c = namec(name, Aaccess, 0, 0);
	if(!(c->qid.type & QTDIR)){
		cclose(c);
		error(Enotdir);
	}
	old = up->dot;
	up->dot = c;
	cclose(old);
	return 0;
}

int
kfd2path(int fd, char *buf, int n)
{
	Chan *c;

	c = fdtochan(fd, -1);
	if(waserror()){
		cclose(c);
		nexterror();
	}
	kstrcpy(buf, c->name != nil ? c->name : "", n);
	poperror();
	cclose(c);
	return 0;
}

/* change what a file's stat record says: name, mode, length... as the device allows */
static int
wstat1(Chan *c, uchar *buf, int n)
{
	int r;

	if(waserror()){
		cclose(c);
		nexterror();
	}
	if(n < 0 || statcheck(buf, n) < 0)
		error(Ebadstat);
	r = devtab[c->type]->wstat(c, buf, n);
	poperror();
	cclose(c);
	return r;
}

int
kwstat(char *name, uchar *buf, int n)
{
	return wstat1(namec(name, Aaccess, 0, 0), buf, n);
}

int
kfwstat(int fd, uchar *buf, int n)
{
	return wstat1(fdtochan(fd, -1), buf, n);
}

int
kremove(char *name)
{
	Chan *c;

	c = namec(name, Aremove, 0, 0);
	if(waserror()){
		chanfree(c);
		nexterror();
	}
	devtab[c->type]->remove(c);	/* closes it, whether or not it was removed */
	poperror();
	chanfree(c);
	return 0;
}

/* a new pipe's two ends, open, as fd[0] and fd[1] */
void
kpipe(int fd[2])
{
	Chan *volatile d, *volatile c0, *volatile c1;
	volatile int f0;

	d = c0 = c1 = nil;
	f0 = -1;
	if(waserror()){
		if(f0 >= 0)
			kclose(f0);
		else
			cclose(c0);
		cclose(c1);
		cclose(d);
		nexterror();
	}
	d = devtab[devno('|')]->attach("");	/* not namec: a pipe needs no device the mask could take away */
	c0 = devtab[d->type]->walk(d, "data");
	c1 = devtab[d->type]->walk(d, "data1");
	if(c0 == nil || c1 == nil)
		error(Egreg);
	c0 = devtab[c0->type]->open(c0, ORDWR);
	c1 = devtab[c1->type]->open(c1, ORDWR);
	c0->name = kstrdup("#|/data");
	c1->name = kstrdup("#|/data1");
	f0 = newfd(c0);
	fd[1] = newfd(c1);
	fd[0] = f0;
	poperror();
	cclose(d);
}
