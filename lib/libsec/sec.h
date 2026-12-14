/*
 * sec.h: libsec, Torch's crypto (D10, docs/userland.md "Libraries").
 * Monocypher's functions as Monocypher names them (monocypher.h), and
 * what Torch puts together from them: the Noise protocol's handshakes for
 * pairing and sealed links (docs/network.md), and random bytes. Functions
 * that can fail return -1 with the error string saying why.
 */
#include "monocypher.h"

enum {
	Keylen		= 32,	/* an X25519 key, private or public; a cipher's key */
	Hashlen		= 64,	/* BLAKE2b's, as Noise uses it */
	Taglen		= 16,	/* Poly1305's */
	Noisemax	= 65535,	/* the longest Noise message, its tag included */
	Noisemsgs	= 3,	/* the most messages a handshake here has */
};

int	genrandom(uchar*, int);	/* n bytes from /dev/random */

/*
 * A Noise CipherState: ChaCha20-Poly1305 (RFC 8439) with the message's
 * number for its nonce. With no key yet, what's sealed is the plaintext.
 */
typedef struct Cipher Cipher;
struct Cipher {
	uchar	k[Keylen];
	u64	n;
	int	haskey;
};

int	aeadseal(Cipher*, uchar *ad, int nad, uchar *in, int n, uchar *out);	/* n+Taglen bytes into out (n with no key) */
int	aeadopen(Cipher*, uchar *ad, int nad, uchar *in, int n, uchar *out);	/* n-Taglen bytes, or -1 if it was changed */

/*
 * A Noise HandshakeState for Noise_XX_25519_ChaChaPoly_BLAKE2b (pairing:
 * neither knows the other's key) or Noise_KK_... (a sealed call: both do).
 * noiseinit, then noisewrite and noiseread in turn, starting with the
 * initiator's write; when noisedone says so, noisesplit gives the two
 * ciphers, and h is the handshake's hash, which pairing shows as digits.
 */
enum {
	Noisexx,
	Noisekk,
};

typedef struct Noise Noise;
struct Noise {
	int	pattern;
	int	initiator;
	int	msg;		/* the next message's number */
	uchar	ck[Hashlen];
	uchar	h[Hashlen];
	Cipher	c;
	uchar	s[Keylen], spub[Keylen];	/* this end's static key */
	uchar	e[Keylen], epub[Keylen];	/* and ephemeral */
	uchar	rs[Keylen], re[Keylen];	/* the other end's */
	int	hase, hasrs, hasre;
};

int	noiseinit(Noise*, int pattern, int initiator, uchar *prologue, int nprologue, uchar *s, uchar *rs);
void	noiseephemeral(Noise*, uchar*);	/* this ephemeral key rather than a random one: for the tests */
int	noisewrite(Noise*, uchar *payload, int n, uchar *msg, int max);	/* the message's length */
int	noiseread(Noise*, uchar *msg, int n, uchar *payload, int max);	/* the payload's length */
int	noisedone(Noise*);
void	noisesplit(Noise*, Cipher *send, Cipher *recv);	/* and forgets the rest */

char*	seccheck(void);	/* nil, or which of libsec's answers isn't the published one (check.c) */

int	enc16(char *out, int max, uchar *in, int n);	/* hex, NUL-terminated: its length, or -1 if out's too small */
int	dec16(uchar *out, int max, char *in, int n);	/* the bytes, or -1 if it isn't hex or out's too small */

/*
 * A handshake through Tinderbox (docs/network.md, "Tinderbox"): start is
 * what's written to its rpc ("call kk laptop", "answer xx"); the
 * messages go over fd as records. What it made comes back in a Handshake.
 */
enum {
	Namelen		= 28,	/* a machine's name, and a profile's */
	Maxrecord	= 65535,	/* a record's length, its tag included */
};

typedef struct Handshake Handshake;
struct Handshake {
	char	name[Namelen];	/* the other end's */
	uchar	key[Keylen];	/* and its public key */
	uchar	hash[Hashlen];
	Cipher	send, recv;
};

int	handshake(char *keys, char *start, int fd, Handshake*);	/* keys is where Tinderbox is: /n/keys */
int	putrec(int fd, uchar*, int n);	/* a record: two bytes of length, the high first, then it */
int	getrec(int fd, uchar*, int max);	/* its length, or -1 ("hungup" at the connection's end) */
int	sealrec(int fd, Cipher*, uchar*, int n);	/* a record of n bytes, sealed */
int	openrec(int fd, Cipher*, uchar*, int max);	/* and opened: its length, or -1 */

/*
 * A sealed link (docs/network.md, "Sealed links"): sealrelay starts two
 * processes that move what's written to plain to net, sealed, and what
 * comes from net to plain, opened, until either side ends; then both go.
 * sealdial calls machine (at addr, if its name isn't the address) and
 * asks for service: what's written to and read from the fd it returns
 * is the service's.
 */
int	sealrelay(int plain, int net, Handshake*);
int	sealdial(char *keys, char *machine, char *addr, char *service, Handshake*);

/*
 * TLS 1.2 by BearSSL (docs/network.md, "TLS"): tlsclient does the
 * handshake on fd, checking the server's certificate against the roots
 * (a file of PEM certificates; nil is Tlsroots) and host, the name it was
 * called by; then what's written to and read from the fd it returns goes
 * over fd, which the caller may close.
 */
#define Tlsroots	"/lib/tls/roots"
int	tlsclient(int fd, char *host, char *roots);
