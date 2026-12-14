#include <u.h>
#include <libc.h>
#include <sec.h>
#include "ash.h"

/*
 * remote.c: an arena on another machine (docs/storage.md, "Snapshots on
 * another machine"). ash snap -r calls it over a sealed link, asking for
 * the service ash, and seal runs ash store at the far end, which holds
 * the arena's lock for as long as the call lasts. Messages both ways are
 * a u32 length (little-endian), then an op and what it carries:
 *
 *	l		l, a byte of length and the caller's name, and the
 *			hashes of the caller's roots, in order (the newest
 *			that fit)
 *	r type hash	r and the block's data
 *	w type data	w, a byte (1 if it was new) and the block's hash
 *	R hash		R: the root block with that hash is a snapshot now
 *
 * and any can be answered e and why not. The caller's name is the one
 * it was paired as, which Tinderbox gave seal ($peer): its snapshots'
 * source, which a root must have to be taken. A machine adds its own
 * snapshots, and sees only those.
 */

enum {
	Maxmsg	= 2 + Hashsize + Blocksize,
	Maxroots = 1<<20,
};

static uchar mbuf[4 + Maxmsg];

static int
readn(int fd, uchar *p, long n)
{
	long k, done;

	for(done = 0; done < n; done += k)
		if((k = read(fd, p + done, n - done)) <= 0){
			if(k == 0)
				werrstr("hungup");
			return -1;
		}
	return 0;
}

/* op, then a and b, as one message */
static int
putmsg(int fd, int op, uchar *a, int na, uchar *b, int nb)
{
	int n;

	n = 1 + na + nb;
	if(n > Maxmsg){
		werrstr("message too long");
		return -1;
	}
	p32(mbuf, n);
	mbuf[4] = op;
	if(na > 0)
		memmove(mbuf+5, a, na);
	if(nb > 0)
		memmove(mbuf+5+na, b, nb);
	if(write(fd, mbuf, 4+n) != 4+n)
		return -1;
	return 0;
}

/* a message into buf: its length, the op first */
static long
getmsg(int fd, uchar *buf, long max)
{
	uchar h[4];
	long n;

	if(readn(fd, h, 4) < 0)
		return -1;
	n = g32(h);
	if(n < 1 || n > max){
		werrstr("bad message");
		return -1;
	}
	if(readn(fd, buf, n) < 0)
		return -1;
	return n;
}

/* the reply to what was sent, which must be op: its length */
static long
reply(Arena *a, int op, uchar *buf, long max)
{
	long n;

	if((n = getmsg(a->rfd, buf, max)) < 0)
		return -1;
	if(buf[0] == 'e'){
		buf[n < max ? n : max-1] = 0;
		werrstr("%s: %s", a->file, (char*)buf+1);
		return -1;
	}
	if(buf[0] != op){
		werrstr("%s: bad reply", a->file);
		return -1;
	}
	return n;
}

static uchar rbuf[Maxmsg+1];

Arena*
arenadial(char *keys, char *machine, char *addr)
{
	Handshake h;
	Arena *a;
	long n;
	int i;

	if((a = mallocz(sizeof *a, 1)) == nil)
		return nil;
	a->fd = a->ifd = a->lockfd = -1;
	for(i = 0; i < Ncache; i++)
		a->cache[i].n = -1;
	if((a->file = strdup(machine)) == nil)
		goto bad;
	if((a->rfd = sealdial(keys, machine, addr, "ash", &h)) < 0){
		werrstr("%s: %r", machine);
		goto bad;
	}
	if(putmsg(a->rfd, 'l', nil, 0, nil, 0) < 0 || (n = reply(a, 'l', rbuf, sizeof rbuf)) < 0)
		goto bad;
	if(n < 2 || n < 2 + rbuf[1] || rbuf[1] == 0 || (n - 2 - rbuf[1]) % Hashsize != 0){
		werrstr("%s: bad reply", machine);
		goto bad;
	}
	if((a->source = malloc(rbuf[1] + 1)) == nil)
		goto bad;
	memmove(a->source, rbuf+2, rbuf[1]);
	a->source[rbuf[1]] = 0;
	/* each root's hash; a root is found by its place in the list */
	a->nroot = (n - 2 - rbuf[1]) / Hashsize;
	if((a->rhash = malloc((a->nroot+1) * Hashsize)) == nil || (a->roots = malloc((a->nroot+1) * sizeof *a->roots)) == nil)
		goto bad;
	memmove(a->rhash, rbuf + 2 + rbuf[1], a->nroot * Hashsize);
	for(i = 0; i < a->nroot; i++)
		a->roots[i] = i;
	return a;
bad:
	arenaclose(a);
	return nil;
}

int
rwrite(Arena *a, int type, uchar *data, int n, uchar *hash)
{
	uchar t;

	t = type;
	if(putmsg(a->rfd, 'w', &t, 1, data, n) < 0)
		return -1;
	if(reply(a, 'w', rbuf, sizeof rbuf) != 2 + Hashsize)
		return -1;
	if(memcmp(rbuf+2, hash, Hashsize) != 0){
		werrstr("%s: block stored with another hash", a->file);
		return -1;
	}
	a->nwrite += rbuf[1];
	return 0;
}

int
rread(Arena *a, uchar *hash, int type, uchar *buf, int max)
{
	uchar q[1+Hashsize];
	long n;

	q[0] = type;
	memmove(q+1, hash, Hashsize);
	if(putmsg(a->rfd, 'r', q, sizeof q, nil, 0) < 0 || (n = reply(a, 'r', rbuf, sizeof rbuf)) < 0)
		return -1;
	if(n - 1 > max){
		werrstr("block %s too big", hashfmt(hash));
		return -1;
	}
	memmove(buf, rbuf+1, n-1);
	return n-1;
}

int
rroot(Arena *a, uchar *hash)
{
	if(putmsg(a->rfd, 'R', hash, Hashsize, nil, 0) < 0 || reply(a, 'R', rbuf, sizeof rbuf) < 0)
		return -1;
	return 0;
}

/*
 * The far end: ash store, with the call as standard input and output.
 * The arena is opened for writing once the first message has come, so
 * that a refusal (in use, say) is its reply.
 */

/* an error as the reply, and 0 to go on */
static int
refuse(int fd)
{
	char e[ERRMAX];

	snprint(e, sizeof e, "%r");
	return putmsg(fd, 'e', (uchar*)e, strlen(e), nil, 0);
}

/* the peer's name and its roots' hashes, into rbuf after the op: their length */
static long
listroots(Arena *a, char *peer)
{
	Root *r;
	long n;
	int i;

	rbuf[1] = strlen(peer);
	memmove(rbuf+2, peer, rbuf[1]);
	n = 1 + rbuf[1];
	/*
	 * The newest that fit in a message (over 2,000): all the caller needs
	 * is its last snapshot of the tree and today's names.
	 */
	for(i = a->nroot - 1; i >= 0 && n + Hashsize <= Maxmsg - 1; i--){
		if((r = rootload(a, a->roots[i])) == nil)
			continue;
		if(strcmp(r->source, peer) == 0){
			memmove(rbuf + 1 + n, r->hash, Hashsize);
			n += Hashsize;
		}
		rootfree(r);
	}
	/* newest first: put back in the order they were taken */
	for(i = 0; i < (n - 1 - rbuf[1]) / Hashsize / 2; i++){
		uchar t[Hashsize], *x, *y;

		x = rbuf + 2 + rbuf[1] + i*Hashsize;
		y = rbuf + 1 + n - (i+1)*Hashsize;
		memmove(t, x, Hashsize);
		memmove(x, y, Hashsize);
		memmove(y, t, Hashsize);
	}
	return n;
}

static int
addroot(Arena *a, uchar *hash, char *peer)
{
	Root *r;
	vlong off;
	int ok;

	if((off = arenablock(a, hash)) < 0){
		werrstr("no such block");
		return -1;
	}
	if((r = rootload(a, off)) == nil)
		return -1;
	ok = strcmp(r->source, peer) == 0;
	rootfree(r);
	if(!ok){
		werrstr("a root of another machine's");
		return -1;
	}
	if(arenaroot(a, off) < 0 || arenasync(a) < 0)
		return -1;
	return 0;
}

void
store(char *file, char *ifile)
{
	static uchar m[Maxmsg+1];
	uchar hash[Hashsize];
	char *peer;
	Arena *a;
	long n, k;
	uvlong was;

	if((peer = getenv("peer")) == nil || peer[0] == 0 || strlen(peer) > 255)
		sysfatal("no $peer: ash store is run by seal");
	a = nil;
	while((n = getmsg(0, m, Maxmsg)) > 0){
		if(a == nil){
			if(file == nil)
				werrstr("no arena here: no /adm/ash");
			if(file == nil || (a = arenaopen(file, ifile, 1)) == nil){
				refuse(1);
				break;
			}
		}
		switch(m[0]){
		case 'l':
			k = listroots(a, peer);
			if(putmsg(1, 'l', rbuf+1, k, nil, 0) < 0)
				goto out;
			continue;
		case 'r':
			if(n != 2 + Hashsize)
				break;
			if((k = arenaread(a, m+2, m[1], rbuf+1, Blocksize)) < 0){
				if(refuse(1) < 0)
					goto out;
				continue;
			}
			if(putmsg(1, 'r', rbuf+1, k, nil, 0) < 0)
				goto out;
			continue;
		case 'w':
			if(n < 2 || m[1] < Tdata || m[1] > Troot)
				break;
			was = a->nwrite;
			if(arenawrite(a, m[1], m+2, n-2, hash) < 0){
				if(refuse(1) < 0)
					goto out;
				continue;
			}
			rbuf[0] = a->nwrite != was;
			if(putmsg(1, 'w', rbuf, 1, hash, Hashsize) < 0)
				goto out;
			continue;
		case 'R':
			if(n != 1 + Hashsize)
				break;
			if(addroot(a, m+1, peer) < 0){
				if(refuse(1) < 0)
					goto out;
				continue;
			}
			if(putmsg(1, 'R', nil, 0, nil, 0) < 0)
				goto out;
			continue;
		}
		werrstr("bad message");
		refuse(1);
		break;
	}
out:
	/* blocks written for a root never sent stay, as a failed snapshot's do */
	if(a != nil)
		arenasync(a);
	arenaclose(a);
	exits(nil);
}
