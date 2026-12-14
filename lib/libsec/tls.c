/*
 * tls.c: a TLS 1.2 client by BearSSL (docs/network.md, "TLS"; D10).
 * tlsclient does the handshake on a connection, checking the server's
 * certificate against the roots (a file of PEM certificates) and the
 * name it was called by, then leaves two processes to carry what the
 * caller writes and reads, as sealrelay does for a sealed link: each has
 * its own copy of the engine and uses only its own direction of it, which
 * after the handshake depend on nothing of each other's.
 */
#include <u.h>
#include <libc.h>
#include "sec.h"
#include "bearssl.h"

enum {
	Maxfd	= 128,		/* closed in the relay, but for its two */
	Bufsize	= 8192,
	Unixday0 = 719528,	/* 1970-01-01, in the days from year 0 BearSSL counts */
};

typedef struct Buf Buf;
struct Buf {
	uchar	*p;
	usize	n, max;
	int	nomem;
};

typedef struct Roots Roots;
struct Roots {
	br_x509_trust_anchor	*ta;
	int	n, max;
};

typedef struct Tls Tls;
struct Tls {
	br_ssl_client_context	cc;
	br_x509_minimal_context	xc;
	uchar	io[BR_SSL_BUFSIZE_BIDI];
};

/* forward secrecy, and an AEAD; nothing older (BearSSL's ssl_client_full.c has every suite and why its order) */
static const u16 suites[] = {
	BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
	BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
	BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
	BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
	BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
	BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
};

/* SHA-1 for the signatures of the certificates that still have it; not MD5 */
static struct {
	int	id;
	const br_hash_class *h;
} hashes[] = {
	{br_sha1_ID,	&br_sha1_vtable},
	{br_sha224_ID,	&br_sha224_vtable},
	{br_sha256_ID,	&br_sha256_vtable},
	{br_sha384_ID,	&br_sha384_vtable},
	{br_sha512_ID,	&br_sha512_vtable},
};

static void
bufadd(void *v, const void *src, size_t n)
{
	Buf *b;
	uchar *p;
	usize max;

	b = v;
	if(b->nomem)
		return;
	if(b->n + n > b->max){
		max = b->max*2 + n;
		if((p = realloc(b->p, max)) == nil){
			b->nomem = 1;
			return;
		}
		b->p = p;
		b->max = max;
	}
	memmove(b->p + b->n, src, n);
	b->n += n;
}

static uchar*
memdup(const uchar *p, usize n)
{
	uchar *q;

	if((q = malloc(n > 0 ? n : 1)) != nil)
		memmove(q, p, n);
	return q;
}

static void
freeroots(Roots *r)
{
	br_x509_trust_anchor *ta;
	int i;

	for(i = 0; i < r->n; i++){
		ta = &r->ta[i];
		free(ta->dn.data);
		if(ta->pkey.key_type == BR_KEYTYPE_RSA){
			free(ta->pkey.key.rsa.n);
			free(ta->pkey.key.rsa.e);
		}else
			free(ta->pkey.key.ec.q);
	}
	free(r->ta);
	r->ta = nil;
	r->n = r->max = 0;
}

/* a certificate, as a root: its name and its key. 0 if it's one BearSSL can't use too, -1 if memory's gone */
static int
addroot(Roots *r, Buf *der)
{
	br_x509_decoder_context *dc;
	br_x509_trust_anchor *ta;
	br_x509_pkey *pk;
	Buf dn;
	int max, ok;

	if(r->n == r->max){
		max = r->max*2 + 16;
		if((ta = realloc(r->ta, max*sizeof *ta)) == nil)
			return -1;
		r->ta = ta;
		r->max = max;
	}
	if((dc = malloc(sizeof *dc)) == nil)
		return -1;
	memset(&dn, 0, sizeof dn);
	br_x509_decoder_init(dc, bufadd, &dn);
	br_x509_decoder_push(dc, der->p, der->n);
	ok = dn.nomem ? -1 : 0;
	if(ok == 0 && dn.n > 0 && (pk = br_x509_decoder_get_pkey(dc)) != nil){
		ta = &r->ta[r->n++];	/* there, so that freeroots frees what's made of it */
		memset(ta, 0, sizeof *ta);
		ta->dn.data = dn.p;
		ta->dn.len = dn.n;
		dn.p = nil;
		ta->flags = br_x509_decoder_isCA(dc) ? BR_X509_TA_CA : 0;
		ta->pkey.key_type = pk->key_type;
		if(pk->key_type == BR_KEYTYPE_RSA){
			ta->pkey.key.rsa.n = memdup(pk->key.rsa.n, pk->key.rsa.nlen);
			ta->pkey.key.rsa.nlen = pk->key.rsa.nlen;
			ta->pkey.key.rsa.e = memdup(pk->key.rsa.e, pk->key.rsa.elen);
			ta->pkey.key.rsa.elen = pk->key.rsa.elen;
			if(ta->pkey.key.rsa.n == nil || ta->pkey.key.rsa.e == nil)
				ok = -1;
		}else{
			ta->pkey.key.ec.curve = pk->key.ec.curve;
			ta->pkey.key.ec.q = memdup(pk->key.ec.q, pk->key.ec.qlen);
			ta->pkey.key.ec.qlen = pk->key.ec.qlen;
			if(ta->pkey.key.ec.q == nil)
				ok = -1;
		}
	}
	free(dn.p);
	free(dc);
	return ok;
}

/* bytes of a file of PEM: -1 if memory's gone */
static int
pempush(br_pem_decoder_context *pem, uchar *p, long n, Buf *der, Roots *r)
{
	usize k;
	int incert;

	incert = pem->dest != nil;
	for(; n > 0; p += k, n -= k){
		k = br_pem_decoder_push(pem, p, n);
		switch(br_pem_decoder_event(pem)){
		case BR_PEM_BEGIN_OBJ:
			incert = strcmp(br_pem_decoder_name(pem), "CERTIFICATE") == 0 ||
				strcmp(br_pem_decoder_name(pem), "X509 CERTIFICATE") == 0;
			der->n = 0;
			br_pem_decoder_setdest(pem, incert ? bufadd : nil, der);
			break;
		case BR_PEM_END_OBJ:
			if(incert && (der->nomem || addroot(r, der) < 0))
				return -1;
			incert = 0;
			br_pem_decoder_setdest(pem, nil, nil);
			break;
		case BR_PEM_ERROR:		/* a broken one is passed over too */
			incert = 0;
			br_pem_decoder_setdest(pem, nil, nil);
			break;
		}
	}
	return 0;
}

/* the certificates in a file of PEM, as roots; anything else there (a key, say) is passed over */
static int
readroots(char *file, Roots *r)
{
	br_pem_decoder_context pem;
	uchar buf[Bufsize];
	Buf der;
	long n;
	int fd;

	if((fd = open(file, OREAD)) < 0){
		werrstr("%s: %r", file);
		return -1;
	}
	br_pem_decoder_init(&pem);
	memset(&der, 0, sizeof der);
	while((n = read(fd, buf, sizeof buf)) > 0)
		if(pempush(&pem, buf, n, &der, r) < 0)
			break;
	/* the decoder takes a line when it sees its end: a file's last may have none */
	if(n == 0)
		n = pempush(&pem, (uchar*)"\n", 1, &der, r);
	close(fd);
	free(der.p);
	if(n < 0){
		werrstr("out of memory");
		freeroots(r);
		return -1;
	}
	return 0;
}

static char*
alertname(int a)
{
	switch(a){
	case 10:	return "unexpected message";
	case 20:	return "bad record mac";
	case 40:	return "handshake failure";
	case 42:	return "bad certificate";
	case 43:	return "unsupported certificate";
	case 47:	return "illegal parameter";
	case 48:	return "unknown ca";
	case 50:	return "decode error";
	case 70:	return "protocol version";
	case 71:	return "insufficient security";
	case 80:	return "internal error";
	case 112:	return "unrecognized name";
	}
	return "an alert";
}

static void
tlserror(int err, char *host, char *roots)
{
	switch(err){
	case BR_ERR_X509_EXPIRED:
		werrstr("%s's certificate has expired, or isn't valid yet", host);
		break;
	case BR_ERR_X509_NOT_TRUSTED:
		werrstr("%s's certificate isn't from a root in %s", host, roots);
		break;
	case BR_ERR_X509_BAD_SERVER_NAME:
		werrstr("the certificate isn't %s's", host);
		break;
	case BR_ERR_UNSUPPORTED_VERSION:
	case BR_ERR_BAD_VERSION:
		werrstr("%s doesn't speak TLS 1.2", host);
		break;
	case BR_ERR_NO_RANDOM:
		werrstr("no randomness for tls");
		break;
	default:
		if(err >= BR_ERR_SEND_FATAL_ALERT)
			werrstr("tls: %s (said to %s)", alertname(err - BR_ERR_SEND_FATAL_ALERT), host);
		else if(err >= BR_ERR_RECV_FATAL_ALERT)
			werrstr("tls: %s, says %s", alertname(err - BR_ERR_RECV_FATAL_ALERT), host);
		else
			werrstr("tls: BearSSL's error %d", err);
	}
}

/* what the engine has to send, sent */
static int
sendrecs(br_ssl_engine_context *e, int net)
{
	uchar *p;
	usize len;
	long n;

	while((p = br_ssl_engine_sendrec_buf(e, &len)) != nil){
		if((n = write(net, p, len)) <= 0)
			return -1;
		br_ssl_engine_sendrec_ack(e, n);
	}
	return 0;
}

/* until the engine can take what's to be sent: 0, or -1 with the error string set */
static int
tlshandshake(br_ssl_engine_context *e, int net, char *host, char *roots)
{
	uchar *p;
	usize len;
	long n;
	uint st;

	for(;;){
		st = br_ssl_engine_current_state(e);
		if(st & BR_SSL_CLOSED){
			tlserror(br_ssl_engine_last_error(e), host, roots);
			return -1;
		}
		if(st & BR_SSL_SENDREC){
			if(sendrecs(e, net) < 0)
				return -1;
			continue;
		}
		if(st & (BR_SSL_SENDAPP|BR_SSL_RECVAPP))
			return 0;
		if((p = br_ssl_engine_recvrec_buf(e, &len)) == nil){
			werrstr("tls: the engine is stuck");
			return -1;
		}
		if((n = read(net, p, len)) <= 0){
			if(n == 0)
				werrstr("%s hung up in tls's handshake", host);
			return -1;
		}
		br_ssl_engine_recvrec_ack(e, n);
	}
}

static void
plain2net(int plain, int net, br_ssl_engine_context *e)
{
	uchar buf[Bufsize], *q, *p;
	usize len, k;
	long n;

	while((n = read(plain, buf, sizeof buf)) > 0){
		for(q = buf; n > 0; q += k, n -= k){
			if((p = br_ssl_engine_sendapp_buf(e, &len)) == nil){
				/* its buffer full of records not sent yet; or it's closed */
				if((br_ssl_engine_current_state(e) & BR_SSL_SENDREC) == 0 || sendrecs(e, net) < 0)
					return;
				k = 0;
				continue;
			}
			k = len < (usize)n ? len : (usize)n;
			memmove(p, q, k);
			br_ssl_engine_sendapp_ack(e, k);
		}
		br_ssl_engine_flush(e, 0);
		if(sendrecs(e, net) < 0)
			return;
	}
	br_ssl_engine_close(e);		/* a close_notify */
	sendrecs(e, net);
}

static void
net2plain(int plain, int net, br_ssl_engine_context *e)
{
	uchar *p;
	usize len;
	long n;

	for(;;){
		if(br_ssl_engine_current_state(e) & BR_SSL_CLOSED)
			return;
		if((p = br_ssl_engine_recvapp_buf(e, &len)) != nil){
			if(write(plain, p, len) != (long)len)
				return;
			br_ssl_engine_recvapp_ack(e, len);
		}else if((p = br_ssl_engine_sendrec_buf(e, &len)) != nil){
			/*
			 * what this copy would answer (a close_notify's, or the refusal
			 * of a renegotiation) isn't sent: the records out are counted by
			 * plain2net's copy, and one from this would make its count wrong
			 */
			br_ssl_engine_sendrec_ack(e, len);
		}else if((p = br_ssl_engine_recvrec_buf(e, &len)) != nil){
			if((n = read(net, p, len)) <= 0)
				return;
			br_ssl_engine_recvrec_ack(e, n);
		}else
			return;
	}
}

/* the two processes; the caller's own is back with 0, or -1 if they couldn't start */
static int
relay(int plain, int net, Tls *t)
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
		net2plain(plain, net, &t->cc.eng);
		postnote(PNPROC, parent, "kill");
		exits(nil);
	}
	plain2net(plain, net, &t->cc.eng);
	postnote(PNPROC, kid, "kill");
	exits(nil);
	return -1;
}

int
tlsclient(int fd, char *host, char *roots)
{
	Roots r;
	Tls *t;
	uchar seed[32];
	long now;
	int i, p[2];

	if(roots == nil)
		roots = Tlsroots;
	memset(&r, 0, sizeof r);
	if(readroots(roots, &r) < 0)
		return -1;
	if(r.n == 0){
		werrstr("no certificates in %s", roots);
		return -1;
	}
	if((t = malloc(sizeof *t)) == nil){
		freeroots(&r);
		werrstr("out of memory");
		return -1;
	}
	br_ssl_client_zero(&t->cc);
	br_ssl_engine_set_versions(&t->cc.eng, BR_TLS12, BR_TLS12);
	br_ssl_engine_add_flags(&t->cc.eng, BR_OPT_NO_RENEGOTIATION);
	br_x509_minimal_init(&t->xc, &br_sha256_vtable, r.ta, r.n);
	br_ssl_engine_set_suites(&t->cc.eng, suites, nelem(suites));
	br_ssl_client_set_default_rsapub(&t->cc);
	br_ssl_engine_set_default_rsavrfy(&t->cc.eng);
	br_ssl_engine_set_default_ecdsa(&t->cc.eng);
	br_x509_minimal_set_rsa(&t->xc, br_ssl_engine_get_rsavrfy(&t->cc.eng));
	br_x509_minimal_set_ecdsa(&t->xc, br_ssl_engine_get_ec(&t->cc.eng), br_ssl_engine_get_ecdsa(&t->cc.eng));
	for(i = 0; i < (int)nelem(hashes); i++){
		br_ssl_engine_set_hash(&t->cc.eng, hashes[i].id, hashes[i].h);
		br_x509_minimal_set_hash(&t->xc, hashes[i].id, hashes[i].h);
	}
	br_ssl_engine_set_x509(&t->cc.eng, &t->xc.vtable);
	br_ssl_engine_set_prf_sha256(&t->cc.eng, &br_tls12_sha256_prf);
	br_ssl_engine_set_prf_sha384(&t->cc.eng, &br_tls12_sha384_prf);
	br_ssl_engine_set_default_aes_gcm(&t->cc.eng);
	br_ssl_engine_set_default_chapol(&t->cc.eng);
	now = time(nil);
	br_x509_minimal_set_time(&t->xc, now/86400 + Unixday0, now%86400);
	br_ssl_engine_set_buffer(&t->cc.eng, t->io, sizeof t->io, 1);

	/* BearSSL has no randomness of its own on Torch: /dev/random's */
	if(genrandom(seed, sizeof seed) < 0)
		goto bad;
	br_ssl_engine_inject_entropy(&t->cc.eng, seed, sizeof seed);
	crypto_wipe(seed, sizeof seed);
	if(!br_ssl_client_reset(&t->cc, host, 0)){
		tlserror(br_ssl_engine_last_error(&t->cc.eng), host, roots);
		goto bad;
	}
	if(tlshandshake(&t->cc.eng, fd, host, roots) < 0)
		goto bad;
	if(pipe(p) < 0)
		goto bad;
	if(relay(p[1], fd, t) < 0){
		close(p[0]);
		close(p[1]);
		goto bad;
	}
	close(p[1]);
	crypto_wipe(t, sizeof *t);
	free(t);
	freeroots(&r);
	return p[0];
bad:
	crypto_wipe(t, sizeof *t);
	free(t);
	freeroots(&r);
	return -1;
}
