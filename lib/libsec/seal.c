/*
 * seal.c: sealed links (docs/network.md, "Sealed links"). After the KK
 * handshake, the calling end sends a record naming the service; the
 * answering end says "ok", or why not; then records each way carry what
 * the two sides write. Two processes move them: one seals what's written
 * to the plaintext end and sends it, the other opens what comes and
 * writes it there. When either side ends, both go, so the other side
 * sees the end too.
 */
#include <u.h>
#include <libc.h>
#include "sec.h"

enum {
	Maxfd	= 128,		/* closed in the relay, but for its two */
	Bufsize	= 32*1024,	/* plaintext a record */
};

static void
plain2net(int plain, int net, Cipher *c)
{
	uchar *buf;
	long n;

	if((buf = malloc(Bufsize+Taglen)) == nil)
		return;
	while((n = read(plain, buf, Bufsize)) > 0)
		if(sealrec(net, c, buf, n) < 0)
			break;
	free(buf);
}

static void
net2plain(int plain, int net, Cipher *c)
{
	uchar *buf;
	int n;

	if((buf = malloc(Maxrecord)) == nil)
		return;
	while((n = openrec(net, c, buf, Maxrecord)) >= 0)
		if(n > 0 && write(plain, buf, n) != n)
			break;
	free(buf);
}

int
sealrelay(int plain, int net, Handshake *h)
{
	int fd, parent, kid;

	switch(rfork(RFPROC|RFFDG|RFNOWAIT|RFNOTEG)){
	case -1:
		return -1;
	case 0:
		break;
	default:
		return 0;
	}
	/* only the two: a copy of the other end of plain's pipe would keep it from ending */
	for(fd = 0; fd < Maxfd; fd++)
		if(fd != plain && fd != net)
			close(fd);
	parent = getpid();
	switch(kid = rfork(RFPROC|RFFDG)){
	case -1:
		exits("rfork");
	case 0:
		crypto_wipe(&h->send, sizeof h->send);
		net2plain(plain, net, &h->recv);
		postnote(PNPROC, parent, "kill");
		exits(nil);
	}
	crypto_wipe(&h->recv, sizeof h->recv);
	plain2net(plain, net, &h->send);
	postnote(PNPROC, kid, "kill");
	exits(nil);
	return -1;
}

int
sealdial(char *keys, char *machine, char *addr, char *service, Handshake *h)
{
	char start[64], ans[ERRMAX], path[128];
	int fd, p[2], n;

	/* Tinderbox says first whether it knows machine, so one it doesn't isn't called at all */
	snprint(start, sizeof start, "call kk %s", machine);
	snprint(path, sizeof path, "%s/rpc", keys);
	if((fd = open(path, ORDWR)) < 0){
		werrstr("no tinderbox at %s", keys);
		return -1;
	}
	n = write(fd, start, strlen(start));
	close(fd);
	if(n < 0)
		return -1;
	if((fd = dial(netmkaddr(addr != nil ? addr : machine, "tcp", "torch"), nil, nil, nil)) < 0)
		return -1;
	if(handshake(keys, start, fd, h) < 0){
		/* the other end hangs up on a machine it doesn't know, saying nothing */
		ans[0] = 0;
		errstr(ans, sizeof ans);
		if(strcmp(ans, "hungup") == 0)
			werrstr("the call was refused");
		else
			werrstr("%s", ans);
		goto bad;
	}
	if(sealrec(fd, &h->send, (uchar*)service, strlen(service)) < 0)
		goto bad;
	if((n = openrec(fd, &h->recv, (uchar*)ans, sizeof ans - 1)) < 0)
		goto bad;
	ans[n] = 0;
	if(strcmp(ans, "ok") != 0){
		werrstr("%s", ans);
		goto bad;
	}
	if(pipe(p) < 0)
		goto bad;
	if(sealrelay(p[1], fd, h) < 0){
		close(p[0]);
		close(p[1]);
		goto bad;
	}
	close(p[1]);
	close(fd);
	crypto_wipe(&h->send, sizeof h->send);
	crypto_wipe(&h->recv, sizeof h->recv);
	return p[0];
bad:
	close(fd);
	crypto_wipe(&h->send, sizeof h->send);
	crypto_wipe(&h->recv, sizeof h->recv);
	return -1;
}
