/*
 * sectest: libsec on the host (docs/build.md, "Host unit tests"), built
 * with ASan and UBSan.
 *
 *	sectest seed rounds
 *
 * First the published answers (lib/libsec/check.c): Monocypher's
 * primitives, and Noise's XX and KK handshakes byte for byte.
 *
 * Then rounds of handshakes between random keys: each must agree on its
 * ciphers and its hash, and a message damaged on the way (a bit changed,
 * cut short), a KK call to the wrong key, a sealed message changed or sent
 * twice, must each fail before anything is believed. Exits 1 at the first
 * difference.
 */
#include <u.h>
#include <libc.h>
#include <sec.h>

enum {
	Maxmsg	= 1024,
};

static u64 rnd;
static u64 theseed;
static long theround;

static u32
below(u32 n)
{
	rnd ^= rnd << 13;
	rnd ^= rnd >> 7;
	rnd ^= rnd << 17;
	return n == 0 ? 0 : (u32)(rnd >> 11) % n;
}

/* the library's: noisewrite's ephemeral keys, when the test hasn't given one */
int
genrandom(uchar *p, int n)
{
	while(n-- > 0)
		*p++ = below(256);
	return 0;
}

static void
bad(char *what, char *why)
{
	printf("sectest: seed %llu round %ld: %s: %s\n", theseed, theround, what, why);
	exit(1);
}

/* one end of a conversation: its handshake, then its two ciphers */
typedef struct End End;
struct End {
	Noise	ns;
	Cipher	send, recv;
	int	split;
};

/* a message from w to r: through the handshake while there is one, sealed after */
static int
sendmsg(End *w, uchar *pay, int n, uchar *msg)
{
	if(!w->split)
		return noisewrite(&w->ns, pay, n, msg, Maxmsg);
	return aeadseal(&w->send, nil, 0, pay, n, msg);
}

static int
recvmsg(End *r, uchar *msg, int n, uchar *pay)
{
	if(!r->split)
		return noiseread(&r->ns, msg, n, pay, Maxmsg);
	return aeadopen(&r->recv, nil, 0, msg, n, pay);
}

static void
splitboth(End *a, End *b)
{
	if(a->split || !noisedone(&a->ns) || !noisedone(&b->ns))
		return;
	noisesplit(&a->ns, &a->send, &a->recv);
	noisesplit(&b->ns, &b->send, &b->recv);
	a->split = b->split = 1;
}

static void
fill(uchar *p, int n)
{
	genrandom(p, n);
}

/* damage a message: a bit changed, or cut short */
static int
damage(uchar *msg, int n)
{
	if(n > 0 && below(3) != 0){
		msg[below(n)] ^= 1 << below(8);
		return n;
	}
	return below(n);
}

/*
 * A handshake between random keys, with a message damaged or the KK call
 * made to the wrong key now and then: it must fail at a read before both
 * ends are done, and otherwise both must agree.
 */
static void
handshake(void)
{
	End e[2];
	uchar prologue[40], is[32], rs[32], ipub[32], rpub[32], o[32], other[32], pay[Maxmsg], msg[Maxmsg], got[Maxmsg];
	int pattern, np, hurt, wrongkey, i, n, k, failed;

	pattern = below(2) ? Noisekk : Noisexx;
	np = below(sizeof prologue + 1);
	fill(prologue, np);
	fill(is, 32);
	fill(rs, 32);
	fill(o, 32);
	crypto_x25519_public_key(ipub, is);
	crypto_x25519_public_key(rpub, rs);
	crypto_x25519_public_key(other, o);
	wrongkey = pattern == Noisekk && below(8) == 0;
	hurt = below(4) == 0 ? (int)below(pattern == Noisexx ? 3 : 2) : -1;
	memset(e, 0, sizeof e);
	if(noiseinit(&e[0].ns, pattern, 1, prologue, np, is, pattern == Noisekk ? (wrongkey ? other : rpub) : nil) < 0
	|| noiseinit(&e[1].ns, pattern, 0, prologue, np, rs, pattern == Noisekk ? ipub : nil) < 0)
		bad("handshake", "noiseinit failed");
	failed = 0;
	for(i = 0; !noisedone(&e[0].ns) || !noisedone(&e[1].ns); i++){
		n = below(200);
		fill(pay, n);
		k = noisewrite(&e[i%2].ns, pay, n, msg, sizeof msg);
		if(k < 0){
			if(failed)	/* the end that failed to read has nothing to say */
				break;
			bad("handshake", "write failed");
		}
		if(i == hurt)
			k = damage(msg, k);
		k = noiseread(&e[1-i%2].ns, msg, k, got, sizeof got);
		if(k < 0){
			failed = 1;
			break;
		}
		/* XX's first message has no tag: damage to it is found at the next */
		if(i != hurt && (k != n || memcmp(got, pay, n) != 0))
			bad("handshake", "a payload doesn't read back");
	}
	if(hurt >= 0 || wrongkey){
		if(!failed)
			bad("handshake", hurt >= 0 ? "a damaged message was believed" : "a call to the wrong key was believed");
		if(noisewrite(&e[0].ns, pay, 0, msg, sizeof msg) >= 0 && noisewrite(&e[1].ns, pay, 0, msg, sizeof msg) >= 0)
			bad("handshake", "a handshake goes on after failing");
		return;
	}
	if(failed)
		bad("handshake", "a good handshake failed");
	if(memcmp(e[0].ns.h, e[1].ns.h, Hashlen) != 0)
		bad("handshake", "the ends' hashes differ");
	if(memcmp(e[0].ns.rs, rpub, 32) != 0 || memcmp(e[1].ns.rs, ipub, 32) != 0)
		bad("handshake", "an end doesn't know the other's key");
	splitboth(&e[0], &e[1]);

	/* sealed messages each way; one changed must fail, and the same again be refused */
	for(i = 0; i < 20; i++){
		n = below(300);
		fill(pay, n);
		k = sendmsg(&e[i%2], pay, n, msg);
		if(k != n + Taglen)
			bad("sealed", "the wrong length");
		if(below(4) == 0){
			uchar copy[Maxmsg];
			int kk;

			memmove(copy, msg, k);
			kk = damage(copy, k);
			if(recvmsg(&e[1-i%2], copy, kk, got) >= 0)
				bad("sealed", "a damaged message was believed");
		}
		if(recvmsg(&e[1-i%2], msg, k, got) != n || memcmp(got, pay, n) != 0)
			bad("sealed", "a message doesn't read back");
		if(recvmsg(&e[1-i%2], msg, k, got) >= 0)
			bad("sealed", "a message was believed twice");
	}
}

int
main(int argc, char **argv)
{
	long rounds;
	char *s;

	if(argc != 3){
		fprintf(stderr, "usage: sectest seed rounds\n");
		return 2;
	}
	theseed = strtoull(argv[1], nil, 10);
	rounds = strtol(argv[2], nil, 10);
	rnd = theseed * 0x9E3779B97F4A7C15ull | 1;
	if((s = seccheck()) != nil)
		bad(s, "not the published answer");
	for(theround = 0; theround < rounds; theround++)
		handshake();
	printf("published answers and %ld handshakes\n", rounds);
	return 0;
}
