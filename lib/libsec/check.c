/*
 * check.c: libsec against the published answers, for the host's test
 * (tests/host/sectest.c) and Torch's (cmd/sectest.c), so a build for
 * either architecture that gets one wrong is caught. Monocypher's
 * primitives: BLAKE2b (RFC 7693), X25519 (RFC 7748), ChaCha20-Poly1305
 * (RFC 8439), Argon2id (RFC 9106); then Noise's XX and KK handshakes and
 * the messages after, byte for byte, as cacophony's test vectors have
 * them (github.com/haskell-cryptography/cacophony, vectors/cacophony.txt,
 * public domain).
 */
#include <u.h>
#include <libc.h>
#include "sec.h"

enum {
	Maxmsg	= 512,
	Nvecmsg	= 6,
};

typedef struct Vec Vec;
struct Vec {
	int	pattern;
	char	*name;
	char	*prologue;
	char	*is, *ie, *rs, *re;	/* the initiator's and responder's static and ephemeral private keys */
	char	*hash;
	struct {
		char	*payload;
		char	*ct;
	} m[Nvecmsg];
};

static Vec vecs[] = {
	{
		Noisexx, "noise XX",
		"4a6f686e2047616c74",
		"e61ef9919cde45dd5f82166404bd08e38bceb5dfdfded0a34c8df7ed542214d1",
		"893e28b9dc6ca8d611ab664754b8ceb7bac5117349a4439a6b0569da977c464a",
		"4a3acbfdb163dec651dfa3194dece676d437029c62a408b4c5ea9114246e4893",
		"bbdb4cdbd309f1a1f2e1456967fe288cadd6f712d65dc7b7793d5e63da6b375b",
		"8cf47d7b3cb5804c0109d48e8bcdbee2cbb65687d8ea2c92994ca361fb86151ad93627b98936cbb32de56e8abb21def3925011ac3e35db9cbeea73ab9a4392c2",
		{
			{"4c756477696720766f6e204d69736573",
			 "ca35def5ae56cec33dc2036731ab14896bc4c75dbb07a61f879f8e3afa4c79444c756477696720766f6e204d69736573"},
			{"4d757272617920526f746862617264",
			 "95ebc60d2b1fa672c1f46a8aa265ef51bfe38e7ccb39ec5be34069f1448088430505b6745ce64a5f33f0e8e3b83f11ce8802bca507f4f2d8b564dbe277e1966116e132faa2dfd70b8b077b9f94b913df5056ae1319469b824a98d54bbaa82c325595587064f978c4b6d104f7596e6f"},
			{"462e20412e20486179656b",
			 "99579e1c1ee15e422a57ddd6b16d37087b17558e8369c18991b4b2ca3a824abf904cdcf5458b5431a75af034ca9e9b982de039eaaf156775e2d580cd4e5ebae89c3f8cb2594b556d8a8169"},
			{"4361726c204d656e676572",
			 "fc56eea290b3f3a21aac0c70cd5787b5ee99be37d2f4d751329b55"},
			{"4a65616e2d426170746973746520536179",
			 "bb31c9da10d5639a4cdb88a12f5c61de41bbc7df09bf75d94f8184fe4157f5c68f"},
			{"457567656e2042f6686d20766f6e2042617765726b",
			 "f6199cadb152fb27f82be0a0891ec76a33598ae92a46cab2fb5a8ed5bf48b7f267f8370af7"},
		},
	},
	{
		Noisekk, "noise KK",
		"4a6f686e2047616c74",
		"e61ef9919cde45dd5f82166404bd08e38bceb5dfdfded0a34c8df7ed542214d1",
		"893e28b9dc6ca8d611ab664754b8ceb7bac5117349a4439a6b0569da977c464a",
		"4a3acbfdb163dec651dfa3194dece676d437029c62a408b4c5ea9114246e4893",
		"bbdb4cdbd309f1a1f2e1456967fe288cadd6f712d65dc7b7793d5e63da6b375b",
		"76dbc866183c8ee7363dbf0ebab8d6355010245f9817aa78359818a03a052586d7e8b4bb2ae5622a1a61212df90af04bb2b2cc189ce0e819ba0c4970c9f71805",
		{
			{"4c756477696720766f6e204d69736573",
			 "ca35def5ae56cec33dc2036731ab14896bc4c75dbb07a61f879f8e3afa4c7944f79a1d4b21fc3ea4a0c87213b8b4f0599d758682c26a3ae5e09195a3e742bc74"},
			{"4d757272617920526f746862617264",
			 "95ebc60d2b1fa672c1f46a8aa265ef51bfe38e7ccb39ec5be34069f144808843e20b1bf85731f75d7e21b5d54baaa66341de4292c3d42571c1bd7e7f1abe38"},
			{"462e20412e20486179656b",
			 "25bfaa58833b07cdd6af7c07f2c51daac681a8ac0a02dd373259bd"},
			{"4361726c204d656e676572",
			 "ef586cff556dec8ef0053871ff0d4bf3f2c72e842487ec6d1da69f"},
			{"4a65616e2d426170746973746520536179",
			 "3265d50513550a354425d0218ba1e5f25d4994ce8990e6964398dba5982dbcbd85"},
			{"457567656e2042f6686d20766f6e2042617765726b",
			 "f11c02d5c3223d7b9281b52e1b134962b91bc3bfbd1646354dab9fc19b66bf6c1e0a6f431e"},
		},
	},
};

static int
unhex(char *s, uchar *p, int max)
{
	int n, hi, lo;

	for(n = 0; n < max && s[0] != 0 && s[1] != 0; s += 2, n++){
		hi = s[0] <= '9' ? s[0]-'0' : s[0]-'a'+10;
		lo = s[1] <= '9' ? s[1]-'0' : s[1]-'a'+10;
		p[n] = hi<<4 | lo;
	}
	return n;
}

static int
same(uchar *got, int ngot, char *wanthex)
{
	uchar want[Maxmsg];
	int n;

	n = unhex(wanthex, want, sizeof want);
	return ngot == n && memcmp(got, want, n) == 0;
}

static char*
primitives(void)
{
	static uchar work[32*1024];
	uchar h[64], a[32], b[32], k[32], tag[16], ct[128], pt[128], nonce[12], ad[16], salt[16], secret[8];
	char *s;
	crypto_aead_ctx ctx;
	crypto_argon2_config cfg;
	crypto_argon2_inputs in;
	crypto_argon2_extras ex;
	int n, i;

	/* RFC 7693, appendix A */
	crypto_blake2b(h, 64, (uchar*)"abc", 3);
	if(!same(h, 64, "ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d1"
		"7d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923"))
		return "blake2b";

	/* RFC 7748, 6.1 */
	unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", a, 32);
	unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", b, 32);
	crypto_x25519_public_key(k, a);
	if(!same(k, 32, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a"))
		return "x25519 public key";
	crypto_x25519_public_key(k, b);
	crypto_x25519(h, a, k);
	if(!same(h, 32, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742"))
		return "x25519 shared secret";

	/* RFC 8439, 2.8.2 */
	for(i = 0; i < 32; i++)
		k[i] = 0x80 + i;
	unhex("070000004041424344454647", nonce, 12);
	n = unhex("50515253c0c1c2c3c4c5c6c7", ad, sizeof ad);
	s = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
	crypto_aead_init_ietf(&ctx, k, nonce);
	crypto_aead_write(&ctx, ct, tag, ad, n, (uchar*)s, strlen(s));
	if(!same(ct, strlen(s), "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6"
		"3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b3692ddbd7f2d778b8c9803aee328091b58"
		"fab324e4fad675945585808b4831d7bc3ff4def08e4b7a9de576d26586cec64b6116")
	|| !same(tag, 16, "1ae10b594f09e26a7e902ecbd0600691"))
		return "chacha20-poly1305";
	crypto_aead_init_ietf(&ctx, k, nonce);
	if(crypto_aead_read(&ctx, pt, tag, ad, n, ct, strlen(s)) != 0 || memcmp(pt, s, strlen(s)) != 0)
		return "chacha20-poly1305 opening";

	/* RFC 9106, 5.3: Argon2id, t=3, m=32 KiB, p=4, with a secret and associated data */
	memset(a, 1, 32);
	memset(salt, 2, 16);
	memset(secret, 3, 8);
	memset(ad, 4, 12);
	cfg = (crypto_argon2_config){CRYPTO_ARGON2_ID, 32, 3, 4};
	in = (crypto_argon2_inputs){a, salt, 32, 16};
	ex = (crypto_argon2_extras){secret, ad, 8, 12};
	crypto_argon2(h, 32, work, cfg, in, ex);
	if(!same(h, 32, "0d640df58d78766c08c037a34a8b53c9d01ef0452d75b65eb52520e96b01e659"))
		return "argon2id";
	return nil;
}

/* the vector's six messages from end to end, through the handshake, then sealed */
static char*
vector(Vec *v)
{
	Noise ns[2];
	Cipher send[2], recv[2];
	uchar prologue[64], is[32], ie[32], rs[32], re[32], ipub[32], rpub[32], pay[Maxmsg], msg[Maxmsg], got[Maxmsg];
	int np, i, n, k, w, split;

	np = unhex(v->prologue, prologue, sizeof prologue);
	unhex(v->is, is, 32);
	unhex(v->ie, ie, 32);
	unhex(v->rs, rs, 32);
	unhex(v->re, re, 32);
	crypto_x25519_public_key(ipub, is);
	crypto_x25519_public_key(rpub, rs);
	if(noiseinit(&ns[0], v->pattern, 1, prologue, np, is, v->pattern == Noisekk ? rpub : nil) < 0
	|| noiseinit(&ns[1], v->pattern, 0, prologue, np, rs, v->pattern == Noisekk ? ipub : nil) < 0)
		return v->name;
	noiseephemeral(&ns[0], ie);
	noiseephemeral(&ns[1], re);
	split = 0;
	for(i = 0; i < Nvecmsg; i++){
		w = i%2;
		n = unhex(v->m[i].payload, pay, sizeof pay);
		if(!split){
			k = noisewrite(&ns[w], pay, n, msg, sizeof msg);
			if(k < 0 || !same(msg, k, v->m[i].ct) || noiseread(&ns[1-w], msg, k, got, sizeof got) != n)
				return v->name;
		}else{
			k = aeadseal(&send[w], nil, 0, pay, n, msg);
			if(k < 0 || !same(msg, k, v->m[i].ct) || aeadopen(&recv[1-w], nil, 0, msg, k, got) != n)
				return v->name;
		}
		if(memcmp(got, pay, n) != 0)
			return v->name;
		if(!split && noisedone(&ns[0]) && noisedone(&ns[1])){
			if(!same(ns[0].h, Hashlen, v->hash) || !same(ns[1].h, Hashlen, v->hash))
				return v->name;
			noisesplit(&ns[0], &send[0], &recv[0]);
			noisesplit(&ns[1], &send[1], &recv[1]);
			split = 1;
		}
	}
	if(memcmp(ns[0].rs, rpub, 32) != 0 || memcmp(ns[1].rs, ipub, 32) != 0)
		return v->name;
	return nil;
}

/* nil, or what didn't give the published answer */
char*
seccheck(void)
{
	char *s;
	usize i;

	if((s = primitives()) != nil)
		return s;
	for(i = 0; i < nelem(vecs); i++)
		if((s = vector(&vecs[i])) != nil)
			return s;
	return nil;
}
