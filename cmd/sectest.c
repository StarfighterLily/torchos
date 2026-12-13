#include <u.h>
#include <libc.h>
#include <sec.h>

/*
 * sectest: libsec on Torch (docs/roadmap.md, N13), so each architecture's
 * build of it is checked where it runs.
 *
 *	sectest
 *
 * The published answers (lib/libsec/check.c); then a Noise KK handshake
 * between two processes over a pipe, with keys from /dev/random, and
 * sealed messages each way, one of them changed on the way, which must be
 * refused. tests/host/sectest.c does the same on the host with many more.
 */

enum {
	Maxmsg	= 1024,
	Nmsgs	= 10,
};

static long
readn(int fd, uchar *p, long n)
{
	long k, got;

	for(got = 0; got < n; got += k){
		k = read(fd, p+got, n-got);
		if(k <= 0)
			return -1;
	}
	return got;
}

/* a message on the pipe: two bytes of length, the high first, then it */
static int
putmsg(int fd, uchar *p, int n)
{
	uchar len[2];

	len[0] = n>>8;
	len[1] = n;
	if(write(fd, len, 2) != 2 || write(fd, p, n) != n)
		return -1;
	return 0;
}

static int
getmsg(int fd, uchar *p, int max)
{
	uchar len[2];
	int n;

	if(readn(fd, len, 2) != 2)
		return -1;
	n = len[0]<<8 | len[1];
	if(n > max || readn(fd, p, n) != n)
		return -1;
	return n;
}

static void
fail(char *what)
{
	print("sectest: %s: %r\n", what);
	exits(what);
}

/*
 * One end: the initiator writes first. After the handshake each sends
 * Nmsgs sealed messages in turn, the responder its handshake hash first,
 * which the initiator compares with its own; message 3 from the initiator
 * is sent twice, changed the first time, and the responder must refuse
 * that one and take the next.
 */
static void
end(int fd, int initiator, uchar *s, uchar *rs)
{
	Noise ns;
	Cipher send, recv;
	uchar msg[Maxmsg], pay[Maxmsg], got[Maxmsg];
	int i, n, k;

	if(noiseinit(&ns, Noisekk, initiator, (uchar*)"sectest", 7, s, rs) < 0)
		fail("noiseinit");
	for(i = 0; !noisedone(&ns); i++){
		if((i%2 == 0) == initiator){
			n = snprint((char*)pay, sizeof pay, "handshake %d", i);
			if((k = noisewrite(&ns, pay, n, msg, sizeof msg)) < 0 || putmsg(fd, msg, k) < 0)
				fail("noisewrite");
		}else{
			if((k = getmsg(fd, msg, sizeof msg)) < 0 || noiseread(&ns, msg, k, got, sizeof got) < 0)
				fail("noiseread");
		}
	}
	noisesplit(&ns, &send, &recv);
	for(i = 0; i < Nmsgs; i++){
		if((i%2 == 0) == initiator){
			if(i == 1 && !initiator){
				memmove(pay, ns.h, Hashlen);
				n = Hashlen;
			}else
				n = snprint((char*)pay, sizeof pay, "sealed message %d", i);
			if((k = aeadseal(&send, nil, 0, pay, n, msg)) < 0)
				fail("aeadseal");
			if(i == 4 && initiator){
				msg[k/2] ^= 0x20;
				putmsg(fd, msg, k);
				msg[k/2] ^= 0x20;
			}
			if(putmsg(fd, msg, k) < 0)
				fail("putmsg");
		}else{
			if((k = getmsg(fd, msg, sizeof msg)) < 0)
				fail("getmsg");
			n = aeadopen(&recv, nil, 0, msg, k, got);
			if(i == 4 && !initiator){
				if(n >= 0){
					werrstr("a changed message was believed");
					fail("aeadopen");
				}
				if((k = getmsg(fd, msg, sizeof msg)) < 0)
					fail("getmsg");
				n = aeadopen(&recv, nil, 0, msg, k, got);
			}
			if(n < 0)
				fail("aeadopen");
			if(i == 1 && initiator && (n != Hashlen || memcmp(got, ns.h, Hashlen) != 0)){
				werrstr("the ends' handshake hashes differ");
				fail("hash");
			}
		}
	}
}

void
main(int argc, char **argv)
{
	uchar is[Keylen], rs[Keylen], ipub[Keylen], rpub[Keylen], a[Keylen], b[Keylen];
	int p[2], pid;
	Waitmsg *w;
	char *s;

	USED(argc);
	USED(argv);
	s = seccheck();
	print("published answers: %s\n", s == nil ? "ok" : s);

	if(genrandom(a, sizeof a) < 0 || genrandom(b, sizeof b) < 0)
		fail("genrandom");
	print("random keys differ: %s\n", memcmp(a, b, sizeof a) != 0 ? "ok" : "BAD");

	if(genrandom(is, Keylen) < 0 || genrandom(rs, Keylen) < 0)
		fail("genrandom");
	crypto_x25519_public_key(ipub, is);
	crypto_x25519_public_key(rpub, rs);
	if(pipe(p) < 0)
		fail("pipe");
	switch(pid = fork()){
	case -1:
		fail("fork");
	case 0:
		close(p[0]);
		end(p[1], 0, rs, ipub);
		exits(nil);
	}
	close(p[1]);
	end(p[0], 1, is, rpub);
	w = wait();
	if(w == nil || w->pid != pid)
		fail("wait");
	print("handshake and sealed messages over a pipe: %s\n", w->msg[0] == 0 ? "ok" : w->msg);
	free(w);
	exits(nil);
}
