#include <u.h>
#include <libc.h>
#include "thread.h"
#include "threadimpl.h"

/*
 * Channels (thread.h). One lock, _threadlock, guards every channel, so an
 * alt sees all its channels at once. An operation that can go now goes:
 * a send hands its value to a receiver waiting, or puts it in the buffer;
 * a receive takes from the buffer (and lets a waiting sender into it) or
 * from a sender waiting. One that can't puts each of its alt's entries on
 * its channel's queue and the thread leaves the processor; whoever
 * completes one of them takes them all off, says which (altc), and makes
 * the thread ready, after letting go of the lock, since that may wait for
 * its proc. The first entry that can go is the one that does, so a
 * program's runs are the same every time.
 */

struct Channel {
	int	elemsize;
	int	bufsize;
	int	nbuf;		/* in the buffer, from off */
	int	off;
	uchar	*buf;
	Alt	*sendq;		/* entries of alts waiting to send */
	Alt	*recvq;
};

Channel*
chancreate(int elemsize, int bufsize)
{
	Channel *c;

	if(elemsize < 0 || bufsize < 0)
		return nil;
	c = mallocz(sizeof *c + (usize)elemsize * bufsize, 1);
	if(c == nil)
		return nil;
	c->elemsize = elemsize;
	c->bufsize = bufsize;
	c->buf = (uchar*)(c + 1);
	return c;
}

void
chanfree(Channel *c)
{
	if(c == nil)
		return;
	lock(&_threadlock);
	if(c->sendq != nil || c->recvq != nil)
		sysfatal("chanfree: a thread is waiting on the channel");
	unlock(&_threadlock);
	free(c);
}

static void
copyto(Channel *c, void *to, void *from)
{
	if(c->elemsize == 0)
		return;
	if(from == nil)
		memset(to, 0, c->elemsize);
	else if(to != nil)
		memmove(to, from, c->elemsize);
}

static int
cango(Alt *a)
{
	Channel *c;

	c = a->c;
	switch(a->op){
	case CHANSND:
		return c->recvq != nil || c->nbuf < c->bufsize;
	case CHANRCV:
		return c->sendq != nil || c->nbuf > 0;
	}
	return 0;
}

static void
dequeue(Alt **q, Alt *a)
{
	for(; *q != nil; q = &(*q)->qnext)
		if(*q == a){
			*q = a->qnext;
			return;
		}
}

/* the waiting entry w went: its thread's entries all come off, and it's to be made ready */
static Thread*
woken(Alt *w)
{
	Thread *t;
	Alt *a;

	t = w->thread;
	for(a = t->alt; a->op != CHANEND && a->op != CHANNOBLK; a++)
		if(a->op == CHANSND)
			dequeue(&a->c->sendq, a);
		else if(a->op == CHANRCV)
			dequeue(&a->c->recvq, a);
	t->altc = w - t->alt;
	t->alt = nil;
	return t;
}

/* do a, which can go: the thread it wakes, if any */
static Thread*
go(Alt *a)
{
	Channel *c;
	Alt *w;

	c = a->c;
	if(a->op == CHANSND){
		if((w = c->recvq) != nil){
			copyto(c, w->v, a->v);
			return woken(w);
		}
		copyto(c, c->buf + (usize)((c->off + c->nbuf) % c->bufsize) * c->elemsize, a->v);
		c->nbuf++;
		return nil;
	}
	if(c->nbuf > 0){
		copyto(c, a->v, c->buf + (usize)c->off * c->elemsize);
		c->off = (c->off + 1) % c->bufsize;
		c->nbuf--;
		if((w = c->sendq) == nil)
			return nil;
		/* a sender was waiting for the room just made */
		copyto(c, c->buf + (usize)((c->off + c->nbuf) % c->bufsize) * c->elemsize, w->v);
		c->nbuf++;
		return woken(w);
	}
	w = c->sendq;
	copyto(c, a->v, w->v);
	return woken(w);
}

static void
enqueue(Alt **q, Alt *a)
{
	while(*q != nil)
		q = &(*q)->qnext;
	a->qnext = nil;
	*q = a;
}

int
alt(Alt *alts)
{
	Thread *t, *w;
	Alt *a;
	int n;

	t = _threadself();
	lock(&_threadlock);
	n = 0;
	for(a = alts; a->op != CHANEND && a->op != CHANNOBLK; a++){
		if(a->op == CHANNOP || a->c == nil)
			continue;
		n++;
		if(cango(a)){
			w = go(a);
			unlock(&_threadlock);
			if(w != nil)
				_threadready(w);
			return a - alts;
		}
	}
	if(a->op == CHANNOBLK || n == 0){
		unlock(&_threadlock);
		return a->op == CHANNOBLK ? a - alts : -1;
	}
	for(a = alts; a->op != CHANEND; a++){
		if(a->op == CHANNOP || a->c == nil)
			continue;
		a->thread = t;
		enqueue(a->op == CHANSND ? &a->c->sendq : &a->c->recvq, a);
	}
	t->alt = alts;
	t->state = Blocked;
	/* only this proc runs t again, and it's busy running us until the switch */
	unlock(&_threadlock);
	_threadswitch();
	return t->altc;
}

static int
op(Channel *c, int op, void *v, int block)
{
	Alt a[2];

	a[0].c = c;
	a[0].v = v;
	a[0].op = op;
	a[1].op = block ? CHANEND : CHANNOBLK;
	return alt(a) == 0;
}

int
send(Channel *c, void *v)
{
	return op(c, CHANSND, v, 1);
}

int
recv(Channel *c, void *v)
{
	return op(c, CHANRCV, v, 1);
}

int
nbsend(Channel *c, void *v)
{
	return op(c, CHANSND, v, 0);
}

int
nbrecv(Channel *c, void *v)
{
	return op(c, CHANRCV, v, 0);
}

int
sendp(Channel *c, void *p)
{
	return op(c, CHANSND, &p, 1);
}

void*
recvp(Channel *c)
{
	void *p;

	if(op(c, CHANRCV, &p, 1) != 1)
		return nil;
	return p;
}

int
nbsendp(Channel *c, void *p)
{
	return op(c, CHANSND, &p, 0);
}

void*
nbrecvp(Channel *c)
{
	void *p;

	if(op(c, CHANRCV, &p, 0) != 1)
		return nil;
	return p;
}

int
sendul(Channel *c, uintptr v)
{
	return op(c, CHANSND, &v, 1);
}

uintptr
recvul(Channel *c)
{
	uintptr v;

	if(op(c, CHANRCV, &v, 1) != 1)
		return 0;
	return v;
}
