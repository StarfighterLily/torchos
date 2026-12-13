/*
 * tinder.c: a handshake through Tinderbox's rpc file, and the records
 * that carry it and what's sealed after (docs/network.md, "Tinderbox",
 * "Sealed links"): two bytes of length, the high first, then the record.
 */
#include <u.h>
#include <libc.h>
#include "sec.h"

enum {
	Maxmsg	= 1024,		/* a handshake's message */
	Rpclen	= 2*Maxmsg + 64,
};

static long
readn(int fd, uchar *p, long n)
{
	long k, got;

	for(got = 0; got < n; got += k){
		k = read(fd, p+got, n-got);
		if(k < 0)
			return -1;
		if(k == 0)
			break;
	}
	return got;
}

int
putrec(int fd, uchar *p, int n)
{
	uchar *b;
	int ok;

	if(n < 0 || n > Maxrecord){
		werrstr("record too long");
		return -1;
	}
	if((b = malloc(n+2)) == nil)
		return -1;
	b[0] = n>>8;
	b[1] = n;
	memmove(b+2, p, n);
	ok = write(fd, b, n+2) == n+2;
	free(b);
	return ok ? 0 : -1;
}

int
getrec(int fd, uchar *p, int max)
{
	uchar len[2];
	long k;
	int n;

	k = readn(fd, len, 2);
	if(k != 2){
		if(k >= 0)
			werrstr(k == 0 ? "hungup" : "record cut short");
		return -1;
	}
	n = len[0]<<8 | len[1];
	if(n > max){
		werrstr("record too long");
		return -1;
	}
	if(readn(fd, p, n) != n){
		werrstr("record cut short");
		return -1;
	}
	return n;
}

int
sealrec(int fd, Cipher *c, uchar *p, int n)
{
	uchar *b;
	int k, ok;

	if(n < 0 || n > Maxrecord-Taglen){
		werrstr("record too long");
		return -1;
	}
	if((b = malloc(n+2+Taglen)) == nil)
		return -1;
	k = aeadseal(c, nil, 0, p, n, b+2);
	ok = 0;
	if(k >= 0){
		b[0] = k>>8;
		b[1] = k;
		ok = write(fd, b, k+2) == k+2;
	}
	crypto_wipe(b, n+2+Taglen);
	free(b);
	return ok ? 0 : -1;
}

int
openrec(int fd, Cipher *c, uchar *p, int max)
{
	uchar *b;
	int n;

	if((b = malloc(Maxrecord)) == nil)
		return -1;
	n = getrec(fd, b, Maxrecord);
	if(n >= 0 && n-Taglen > max){
		werrstr("record too long");
		n = -1;
	}
	if(n >= 0)
		n = aeadopen(c, nil, 0, b, n, p);
	free(b);
	return n;
}

static int
done(char *s, Handshake *h)
{
	char *f[7];

	if(tokenize(s, f, nelem(f)) != 6
	|| strlen(f[1]) >= Namelen
	|| dec16(h->key, Keylen, f[2], strlen(f[2])) != Keylen
	|| dec16(h->hash, Hashlen, f[3], strlen(f[3])) != Hashlen
	|| dec16(h->send.k, Keylen, f[4], strlen(f[4])) != Keylen
	|| dec16(h->recv.k, Keylen, f[5], strlen(f[5])) != Keylen){
		werrstr("tinderbox said something strange");
		return -1;
	}
	strcpy(h->name, f[1]);
	h->send.n = h->recv.n = 0;
	h->send.haskey = h->recv.haskey = 1;
	return 0;
}

/* the handshake: rpc's reads say what to do, until it's done */
int
handshake(char *keys, char *start, int fd, Handshake *h)
{
	char path[128], *buf;
	uchar msg[Maxmsg];
	int rpc, n, k, r;

	memset(h, 0, sizeof *h);
	snprint(path, sizeof path, "%s/rpc", keys);
	if((rpc = open(path, ORDWR)) < 0)
		return -1;
	if((buf = malloc(Rpclen)) == nil){
		close(rpc);
		return -1;
	}
	r = -1;
	if(write(rpc, start, strlen(start)) != (long)strlen(start))
		goto out;
	for(;;){
		n = read(rpc, buf, Rpclen-1);
		if(n <= 0){
			if(n == 0)
				werrstr("tinderbox said nothing");
			goto out;
		}
		buf[n] = 0;
		if(strncmp(buf, "send ", 5) == 0){
			k = dec16(msg, sizeof msg, buf+5, n-5);
			if(k < 0){
				werrstr("tinderbox said something strange");
				goto out;
			}
			if(putrec(fd, msg, k) < 0)
				goto out;
		}else if(strcmp(buf, "recv") == 0){
			if((k = getrec(fd, msg, sizeof msg)) < 0)
				goto out;
			strcpy(buf, "recv ");
			enc16(buf+5, Rpclen-5, msg, k);
			n = strlen(buf);
			if(write(rpc, buf, n) != n)
				goto out;
		}else if(strncmp(buf, "done ", 5) == 0){
			r = done(buf, h);
			goto out;
		}else{
			werrstr("tinderbox said something strange");
			goto out;
		}
	}
out:
	crypto_wipe(buf, Rpclen);
	free(buf);
	close(rpc);
	return r;
}
