/*
 * noise.c: the Noise protocol framework's handshakes (noiseprotocol.org,
 * revision 34), XX and KK over 25519, ChaChaPoly and BLAKE2b, put
 * together from Monocypher's primitives as the specification says and no
 * other way (D10). Section numbers are the specification's. It's checked
 * against cacophony's test vectors (tests/host/sectest.c).
 */
#include <u.h>
#include <libc.h>
#include "sec.h"

enum {
	Blocklen	= 128,	/* BLAKE2b's, for HMAC (4.3) */
	Noncelen	= 12,

	/* a message pattern's tokens (7.1) */
	Te		= 1,
	Ts,
	Tee,
	Tes,
	Tse,
	Tss,
	Maxtokens	= 4,
};

/* the patterns (7.4, 7.5): KK's pre-messages (-> s, <- s) are in noiseinit */
static uchar patterns[][Noisemsgs][Maxtokens] = {
	[Noisexx] = {{Te}, {Te, Tee, Ts, Tes}, {Ts, Tse}},
	[Noisekk] = {{Te, Tes, Tss}, {Te, Tee, Tse}},
};

static char *names[] = {
	[Noisexx] = "Noise_XX_25519_ChaChaPoly_BLAKE2b",
	[Noisekk] = "Noise_KK_25519_ChaChaPoly_BLAKE2b",
};

/* ChaChaPoly's nonce (12): 32 bits of zeros, then n, 64 bits little-endian */
static void
mknonce(Cipher *c, uchar *nonce)
{
	int i;

	memset(nonce, 0, 4);
	for(i = 0; i < 8; i++)
		nonce[4+i] = c->n >> 8*i;
}

/*
 * EncryptWithAd (5.1). Monocypher's crypto_aead_write is RFC 8439's
 * ChaCha20-Poly1305 for its first message from crypto_aead_init_ietf; it
 * changes the context's key after, which here is thrown away, so each
 * message is made from a context of its own.
 */
int
aeadseal(Cipher *c, uchar *ad, int nad, uchar *in, int n, uchar *out)
{
	crypto_aead_ctx ctx;
	uchar nonce[Noncelen];

	if(!c->haskey){
		memmove(out, in, n);
		return n;
	}
	if(c->n == ~(u64)0){	/* 2^64-1 is reserved (5.1) */
		werrstr("cipher used up");
		return -1;
	}
	mknonce(c, nonce);
	crypto_aead_init_ietf(&ctx, c->k, nonce);
	crypto_aead_write(&ctx, out, out+n, ad, nad, in, n);
	crypto_wipe(&ctx, sizeof ctx);
	c->n++;
	return n + Taglen;
}

/* DecryptWithAd: n isn't counted for a message that fails (5.1) */
int
aeadopen(Cipher *c, uchar *ad, int nad, uchar *in, int n, uchar *out)
{
	crypto_aead_ctx ctx;
	uchar nonce[Noncelen];
	int bad;

	if(!c->haskey){
		memmove(out, in, n);
		return n;
	}
	if(n < Taglen){
		werrstr("message too short");
		return -1;
	}
	if(c->n == ~(u64)0){
		werrstr("cipher used up");
		return -1;
	}
	mknonce(c, nonce);
	crypto_aead_init_ietf(&ctx, c->k, nonce);
	bad = crypto_aead_read(&ctx, out, in+n-Taglen, ad, nad, in, n-Taglen);
	crypto_wipe(&ctx, sizeof ctx);
	if(bad){
		werrstr("message forged or damaged");
		return -1;
	}
	c->n++;
	return n - Taglen;
}

/* HMAC (RFC 2104) with BLAKE2b, of d1 then d2, under a key of Hashlen bytes (4.3) */
static void
hmac(uchar *out, uchar *key, uchar *d1, int n1, uchar *d2, int n2)
{
	crypto_blake2b_ctx ctx;
	uchar pad[Blocklen], inner[Hashlen];
	int i;

	for(i = 0; i < Blocklen; i++)
		pad[i] = 0x36 ^ (i < Hashlen ? key[i] : 0);
	crypto_blake2b_init(&ctx, Hashlen);
	crypto_blake2b_update(&ctx, pad, Blocklen);
	if(n1 > 0)
		crypto_blake2b_update(&ctx, d1, n1);
	if(n2 > 0)
		crypto_blake2b_update(&ctx, d2, n2);
	crypto_blake2b_final(&ctx, inner);
	for(i = 0; i < Blocklen; i++)
		pad[i] = 0x5c ^ (i < Hashlen ? key[i] : 0);
	crypto_blake2b_init(&ctx, Hashlen);
	crypto_blake2b_update(&ctx, pad, Blocklen);
	crypto_blake2b_update(&ctx, inner, Hashlen);
	crypto_blake2b_final(&ctx, out);
	crypto_wipe(pad, sizeof pad);
	crypto_wipe(inner, sizeof inner);
}

/* HKDF with two outputs (4.3); o1 may be ck */
static void
hkdf(uchar *ck, uchar *ikm, int n, uchar *o1, uchar *o2)
{
	uchar t[Hashlen], one, two;

	one = 1;
	two = 2;
	hmac(t, ck, ikm, n, nil, 0);
	hmac(o1, t, &one, 1, nil, 0);
	hmac(o2, t, o1, Hashlen, &two, 1);
	crypto_wipe(t, sizeof t);
}

/* the SymmetricState's (5.2) */
static void
mixhash(Noise *ns, uchar *d, int n)
{
	crypto_blake2b_ctx ctx;

	crypto_blake2b_init(&ctx, Hashlen);
	crypto_blake2b_update(&ctx, ns->h, Hashlen);
	if(n > 0)
		crypto_blake2b_update(&ctx, d, n);
	crypto_blake2b_final(&ctx, ns->h);
}

static void
mixkey(Noise *ns, uchar *ikm, int n)
{
	uchar k[Hashlen];

	hkdf(ns->ck, ikm, n, ns->ck, k);
	memmove(ns->c.k, k, Keylen);	/* the first 32 bytes of 64 (5.2, HASHLEN 64) */
	ns->c.n = 0;
	ns->c.haskey = 1;
	crypto_wipe(k, sizeof k);
}

static int
encryptandhash(Noise *ns, uchar *in, int n, uchar *out)
{
	n = aeadseal(&ns->c, ns->h, Hashlen, in, n, out);
	if(n >= 0)
		mixhash(ns, out, n);
	return n;
}

/* out must not be in: in is hashed after */
static int
decryptandhash(Noise *ns, uchar *in, int n, uchar *out)
{
	int k;

	k = aeadopen(&ns->c, ns->h, Hashlen, in, n, out);
	if(k >= 0)
		mixhash(ns, in, n);
	return k;
}

/*
 * DH (12.1) and MixKey. A result of all zeros means the other end gave a
 * point of small order; it's refused, as 12.1 allows, since such a key
 * would make the session's keys known to anyone.
 */
static int
dh(Noise *ns, uchar *priv, uchar *pub)
{
	uchar k[Keylen], any;
	int i;

	crypto_x25519(k, priv, pub);
	any = 0;
	for(i = 0; i < Keylen; i++)
		any |= k[i];
	if(any == 0){
		werrstr("noise: the other end's key is bad");
		return -1;
	}
	mixkey(ns, k, Keylen);
	crypto_wipe(k, sizeof k);
	return 0;
}

static int
nmsgs(int pattern)
{
	int n;

	for(n = 0; n < Noisemsgs && patterns[pattern][n][0] != 0; n++)
		;
	return n;
}

/* Initialize (5.3), with KK's pre-messages, the initiator's key first */
int
noiseinit(Noise *ns, int pattern, int initiator, uchar *prologue, int nprologue, uchar *s, uchar *rs)
{
	int n;

	memset(ns, 0, sizeof *ns);
	if(pattern != Noisexx && pattern != Noisekk){
		werrstr("noise: no such pattern");
		return -1;
	}
	if(s == nil || (pattern == Noisekk && rs == nil)){
		werrstr("noise: a key is missing");
		return -1;
	}
	ns->pattern = pattern;
	ns->initiator = initiator;
	n = strlen(names[pattern]);	/* at most Hashlen: padded with zeros, not hashed */
	memmove(ns->h, names[pattern], n);
	memmove(ns->ck, ns->h, Hashlen);
	mixhash(ns, prologue, nprologue);
	memmove(ns->s, s, Keylen);
	crypto_x25519_public_key(ns->spub, ns->s);
	if(rs != nil){
		memmove(ns->rs, rs, Keylen);
		ns->hasrs = 1;
	}
	if(pattern == Noisekk){
		mixhash(ns, initiator ? ns->spub : ns->rs, Keylen);
		mixhash(ns, initiator ? ns->rs : ns->spub, Keylen);
	}
	return 0;
}

void
noiseephemeral(Noise *ns, uchar *e)
{
	memmove(ns->e, e, Keylen);
	crypto_x25519_public_key(ns->epub, ns->e);
	ns->hase = 1;
}

int
noisedone(Noise *ns)
{
	return ns->msg >= nmsgs(ns->pattern);
}

/* the initiator writes the even messages and reads the odd */
static int
myturn(Noise *ns, int writing)
{
	if(ns->msg < 0){
		werrstr("noise: the handshake failed");
		return 0;
	}
	if(noisedone(ns) || ((ns->msg%2 == 0) == (ns->initiator != 0)) != writing){
		werrstr("noise: not this end's turn");
		return 0;
	}
	return 1;
}

/* a token's DH: es and se depend on which end this is (7.1) */
static int
tokendh(Noise *ns, int t)
{
	switch(t){
	case Tee:
		return dh(ns, ns->e, ns->re);
	case Tes:
		return ns->initiator ? dh(ns, ns->e, ns->rs) : dh(ns, ns->s, ns->re);
	case Tse:
		return ns->initiator ? dh(ns, ns->s, ns->re) : dh(ns, ns->e, ns->rs);
	case Tss:
		return dh(ns, ns->s, ns->rs);
	}
	return -1;
}

static int
tooshort(Noise *ns)
{
	werrstr("noise: message too short");
	ns->msg = -1;
	return -1;
}

/* WriteMessage (5.3). A failure leaves the handshake of no more use. */
int
noisewrite(Noise *ns, uchar *payload, int n, uchar *msg, int max)
{
	uchar *t, *p, *ep;
	int k, tag;

	if(!myturn(ns, 1))
		return -1;
	if(max > Noisemax)
		max = Noisemax;
	p = msg;
	ep = msg + max;
	for(t = patterns[ns->pattern][ns->msg]; t < patterns[ns->pattern][ns->msg]+Maxtokens && *t != 0; t++){
		tag = ns->c.haskey ? Taglen : 0;
		switch(*t){
		case Te:
			if(ep-p < Keylen)
				return tooshort(ns);
			if(!ns->hase){
				if(genrandom(ns->e, Keylen) < 0){
					ns->msg = -1;
					return -1;
				}
				noiseephemeral(ns, ns->e);
			}
			memmove(p, ns->epub, Keylen);
			mixhash(ns, p, Keylen);
			p += Keylen;
			break;
		case Ts:
			if(ep-p < Keylen+tag)
				return tooshort(ns);
			k = encryptandhash(ns, ns->spub, Keylen, p);
			if(k < 0){
				ns->msg = -1;
				return -1;
			}
			p += k;
			break;
		default:
			if(tokendh(ns, *t) < 0){
				ns->msg = -1;
				return -1;
			}
		}
	}
	tag = ns->c.haskey ? Taglen : 0;
	if(n < 0 || ep-p < n+tag)
		return tooshort(ns);
	k = encryptandhash(ns, payload, n, p);
	if(k < 0){
		ns->msg = -1;
		return -1;
	}
	ns->msg++;
	return p+k - msg;
}

/* ReadMessage (5.3); payload must not be msg */
int
noiseread(Noise *ns, uchar *msg, int n, uchar *payload, int max)
{
	uchar *t, *p, *ep;
	int k, tag;

	if(!myturn(ns, 0))
		return -1;
	if(n > Noisemax){
		werrstr("noise: message too long");
		ns->msg = -1;
		return -1;
	}
	p = msg;
	ep = msg + n;
	for(t = patterns[ns->pattern][ns->msg]; t < patterns[ns->pattern][ns->msg]+Maxtokens && *t != 0; t++){
		tag = ns->c.haskey ? Taglen : 0;
		switch(*t){
		case Te:
			if(ep-p < Keylen)
				return tooshort(ns);
			memmove(ns->re, p, Keylen);
			ns->hasre = 1;
			mixhash(ns, p, Keylen);
			p += Keylen;
			break;
		case Ts:
			if(ep-p < Keylen+tag)
				return tooshort(ns);
			if(decryptandhash(ns, p, Keylen+tag, ns->rs) < 0){
				ns->msg = -1;
				return -1;
			}
			ns->hasrs = 1;
			p += Keylen+tag;
			break;
		default:
			if(tokendh(ns, *t) < 0){
				ns->msg = -1;
				return -1;
			}
		}
	}
	tag = ns->c.haskey ? Taglen : 0;
	if(ep-p < tag)
		return tooshort(ns);
	if(ep-p-tag > max){
		werrstr("noise: payload too long");
		ns->msg = -1;
		return -1;
	}
	k = decryptandhash(ns, p, ep-p, payload);
	if(k < 0){
		ns->msg = -1;
		return -1;
	}
	ns->msg++;
	return k;
}

/* Split (5.2): the initiator sends with the first, the responder with the second */
void
noisesplit(Noise *ns, Cipher *send, Cipher *recv)
{
	uchar k1[Hashlen], k2[Hashlen];
	Cipher *c1, *c2;

	hkdf(ns->ck, nil, 0, k1, k2);
	c1 = ns->initiator ? send : recv;
	c2 = ns->initiator ? recv : send;
	memset(c1, 0, sizeof *c1);
	memset(c2, 0, sizeof *c2);
	memmove(c1->k, k1, Keylen);
	memmove(c2->k, k2, Keylen);
	c1->haskey = c2->haskey = 1;
	crypto_wipe(k1, sizeof k1);
	crypto_wipe(k2, sizeof k2);
	/* what pairing still wants: the hash and the other end's key */
	crypto_wipe(ns->ck, sizeof ns->ck);
	crypto_wipe(&ns->c, sizeof ns->c);
	crypto_wipe(ns->s, sizeof ns->s);
	crypto_wipe(ns->e, sizeof ns->e);
}
