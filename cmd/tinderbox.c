#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>
#include <sec.h>

/*
 * tinderbox: the key agent (docs/network.md, "Tinderbox"; tinderbox(4)).
 *
 *	tinderbox [-k dir] [-s name] [-m mtpt]
 *	tinderbox [-k dir] -p
 *
 * Holds this machine's X25519 key pair and its peers' public keys, and
 * does the handshakes that need the private key, which never leaves it:
 * a program writes rpc to start one and passes its messages to and from
 * the other end. Its store is dir (/adm/keys): machine, the key pair, and
 * peers. It's posted as /srv/tinderbox and mounted at /n/keys unless told
 * otherwise.
 *
 * machine is "clear" and the private key, or "argon2id", Argon2's blocks
 * and passes, and the salt, nonce and sealed key: sealed under the owner's
 * passphrase, which is asked for on the console at the start. -p sets it.
 */

enum {
	Maxpeers	= 64,
	Maxmsg		= 1024,		/* a handshake's message */
	Rpclen		= 2*Maxmsg + 64,
	Ctllen		= 256,

	/* the passphrase's key (RFC 9106, section 4, the second recommended option, in one lane) */
	Kdfblocks	= 65536,	/* KB: 64 MB */
	Kdfpasses	= 3,
	Kdfmaxblocks	= 1<<20,	/* what's read from machine: 1 GB at most */
	Kdfmaxpasses	= 64,
	Saltlen		= 16,
	Noncelen	= 24,		/* XChaCha20's */
	Maxpass		= 256,
	Tries		= 3,

	Qroot		= 0,
	Qkey,
	Qpeers,
	Qctl,
	Qrpc,
	Nqid,

	/* a conversation's state: what the next read says */
	Cnew		= 0,	/* wants call or answer written */
	Csend,			/* send hex */
	Crecv,			/* recv */
	Cdone,			/* done ... */
	Cdead,			/* failed: wants another start */
};

typedef struct Peer Peer;
struct Peer {
	char	name[Namelen];
	uchar	key[Keylen];
	char	profile[Namelen];
};

typedef struct Conv Conv;
struct Conv {
	int	state;
	int	pattern;
	int	firstkk;	/* answering kk, before the first message says who calls */
	Noise	ns;
	uchar	out[Maxmsg];	/* the message to send */
	int	nout;
	char	name[Namelen];	/* the other end's */
	Cipher	send, recv;
};

static char *names[Nqid] = {"/", "key", "peers", "ctl", "rpc"};
static char *store = "/adm/keys";
static int keptkey;		/* machine is in the store, so peers go there too */
static uchar priv[Keylen], pub[Keylen];
static char sysname[Namelen];
static Peer peers[Maxpeers];
static int npeers;
static uchar prologue[] = "torch";

static void
usage(void)
{
	fprint(2, "usage: tinderbox [-k dir] [-s name] [-m mtpt]\n       tinderbox [-k dir] -p\n");
	exits("usage");
}

/* a machine's or a profile's name: a word of what can be printed */
static int
goodname(char *s)
{
	int n;

	for(n = 0; s[n] != 0; n++)
		if(s[n] <= ' ' || s[n] == 0x7F || s[n] == '/' || s[n] == '\'')
			return 0;
	return n > 0 && n < Namelen;
}

static Peer*
findpeer(char *name)
{
	int i;

	for(i = 0; i < npeers; i++)
		if(strcmp(peers[i].name, name) == 0)
			return &peers[i];
	return nil;
}

/* the peers file's text, which the store keeps too */
static char*
peerstext(void)
{
	char *s, hex[2*Keylen+1];
	int i, n, max;

	max = npeers*(3*Namelen+2*Keylen) + 1;
	s = emalloc9p(max);
	n = 0;
	for(i = 0; i < npeers; i++){
		enc16(hex, sizeof hex, peers[i].key, Keylen);
		n += snprint(s+n, max-n, "%s %s %s\n", peers[i].name, hex, peers[i].profile);
	}
	return s;
}

static int
writefile(char *name, char *s, u32 perm)
{
	char path[256];
	int fd, n, ok;

	snprint(path, sizeof path, "%s/%s", store, name);
	if((fd = create(path, OWRITE|OTRUNC, perm)) < 0)
		return -1;
	n = strlen(s);
	ok = write(fd, s, n) == n;
	close(fd);
	return ok ? 0 : -1;
}

static char*
readfile(char *name, char *buf, int max)
{
	char path[256];
	int fd, n, k;

	snprint(path, sizeof path, "%s/%s", store, name);
	if((fd = open(path, OREAD)) < 0)
		return nil;
	for(n = 0; n < max-1 && (k = read(fd, buf+n, max-1-n)) > 0; n += k)
		;
	close(fd);
	buf[n] = 0;
	return buf;
}

/* add, or change, a peer: nil or an error */
static char*
addpeer(char *name, uchar *key, char *profile)
{
	Peer *p;

	if(!goodname(name) || !goodname(profile))
		return "bad name";
	if((p = findpeer(name)) == nil){
		if(npeers >= Maxpeers)
			return "too many peers";
		p = &peers[npeers++];
	}
	strcpy(p->name, name);
	memmove(p->key, key, Keylen);
	strcpy(p->profile, profile);
	return nil;
}

static char*
savepeers(void)
{
	char *s;
	int r;

	if(!keptkey)
		return nil;
	s = peerstext();
	r = writefile("peers", s, 0600);
	free(s);
	return r < 0 ? "can't write the store's peers" : nil;
}

static void
loadpeers(void)
{
	static char buf[Maxpeers*(3*Namelen+2*Keylen)];
	char *lines[Maxpeers+1], *f[4];
	uchar key[Keylen];
	int n, i;

	if(readfile("peers", buf, sizeof buf) == nil)
		return;
	n = getfields(buf, lines, nelem(lines), 1, "\n");
	for(i = 0; i < n; i++)
		if(tokenize(lines[i], f, nelem(f)) == 3 && dec16(key, Keylen, f[1], strlen(f[1])) == Keylen)
			addpeer(f[0], key, f[2]);
}

/*
 * The passphrase's key: Argon2id (RFC 9106) over it and the salt. Run in
 * a child, so that its work area, blocks KB, goes back when it ends
 * rather than staying in Tinderbox's heap. 0, or -1 if it couldn't be.
 */
static int
passkey(uchar *key, char *pass, uchar *salt, u32 blocks, u32 passes)
{
	crypto_argon2_config c = {CRYPTO_ARGON2_ID, blocks, passes, 1};
	crypto_argon2_inputs in = {(uchar*)pass, salt, strlen(pass), Saltlen};
	Waitmsg *w;
	void *work;
	int p[2], pid, n, k;

	if(pipe(p) < 0)
		return -1;
	switch(pid = rfork(RFPROC|RFFDG)){
	case -1:
		close(p[0]);
		close(p[1]);
		return -1;
	case 0:
		close(p[0]);
		if((work = malloc(blocks*1024)) == nil)
			exits("no memory");
		crypto_argon2(key, Keylen, work, c, in, crypto_argon2_no_extras);
		k = write(p[1], key, Keylen);
		crypto_wipe(key, Keylen);
		exits(k == Keylen ? nil : "write");
	}
	close(p[1]);
	for(n = 0; n < Keylen && (k = read(p[0], key+n, Keylen-n)) > 0; n += k)
		;
	close(p[0]);
	while((w = wait()) != nil && w->pid != pid)
		free(w);
	if(n != Keylen)
		werrstr("argon2's child: %s", w != nil ? w->msg : "lost");
	free(w);
	return n == Keylen ? 0 : -1;
}

/* the line kept in machine: priv in the clear, or sealed under pass (XChaCha20-Poly1305); nil if it can't be */
static char*
keyline(char *pass)
{
	uchar salt[Saltlen], nonce[Noncelen], k[Keylen], box[Keylen+Taglen];
	char hsalt[2*Saltlen+1], hnonce[2*Noncelen+1], hbox[2*sizeof box+1], *s;

	enc16(hbox, sizeof hbox, priv, Keylen);
	if(pass == nil || pass[0] == 0){
		s = smprint("clear %s\n", hbox);
		crypto_wipe(hbox, sizeof hbox);
		return s;
	}
	if(genrandom(salt, Saltlen) < 0 || genrandom(nonce, Noncelen) < 0
	|| passkey(k, pass, salt, Kdfblocks, Kdfpasses) < 0)
		return nil;
	crypto_aead_lock(box, box+Keylen, k, nonce, nil, 0, priv, Keylen);
	crypto_wipe(k, sizeof k);
	enc16(hsalt, sizeof hsalt, salt, Saltlen);
	enc16(hnonce, sizeof hnonce, nonce, Noncelen);
	enc16(hbox, sizeof hbox, box, sizeof box);
	return smprint("argon2id %d %d %s %s %s\n", Kdfblocks, Kdfpasses, hsalt, hnonce, hbox);
}

/*
 * priv from a sealed line's fields: 0; -1 if pass isn't the one it was
 * sealed under; -2 if it isn't a sealed key. With no pass, only whether
 * it is one: 0 or -2.
 */
static int
openkey(char **f, char *pass)
{
	uchar salt[Saltlen], nonce[Noncelen], k[Keylen], box[Keylen+Taglen];
	long blocks, passes;
	int r;

	blocks = strtol(f[1], nil, 10);
	passes = strtol(f[2], nil, 10);
	if(blocks < 8 || blocks > Kdfmaxblocks || passes < 1 || passes > Kdfmaxpasses
	|| dec16(salt, sizeof salt, f[3], strlen(f[3])) != Saltlen
	|| dec16(nonce, sizeof nonce, f[4], strlen(f[4])) != Noncelen
	|| dec16(box, sizeof box, f[5], strlen(f[5])) != sizeof box)
		return -2;
	if(pass == nil)
		return 0;
	if(passkey(k, pass, salt, blocks, passes) < 0)
		sysfatal("%r");
	r = crypto_aead_unlock(priv, box+Keylen, k, nonce, nil, 0, box, Keylen);
	crypto_wipe(k, sizeof k);
	return r == 0 ? 0 : -1;
}

static void
passnote(void *u, char *note)
{
	USED(u);
	noted(strcmp(note, "interrupt") == 0 ? NCONT : NDFLT);
}

/*
 * A line typed at the console with echo and history off, its newline
 * gone (what's past max is dropped): its length, or -1 at the input's
 * end or an interrupt. The console's settings are put back as they were.
 */
static int
readpass(char *prompt, char *pass, int max)
{
	char buf[128], *echo, *hist;
	int cons, ctl, n, k, i, done;

	if((cons = open("/dev/cons", ORDWR)) < 0)
		return -1;
	echo = "on";
	hist = "on";
	if((ctl = open("/dev/consctl", ORDWR)) >= 0){
		if((n = read(ctl, buf, sizeof buf - 1)) > 0){
			buf[n] = 0;
			if(strstr(buf, "echo off") != nil)
				echo = "off";
			if(strstr(buf, "history off") != nil)
				hist = "off";
		}
		fprint(ctl, "echo off");
		fprint(ctl, "history off");
	}
	notify(passnote);
	fprint(cons, "%s", prompt);
	n = 0;
	for(done = 0; !done; ){
		if((k = read(cons, buf, sizeof buf)) <= 0){
			n = -1;
			break;
		}
		for(i = 0; i < k && !done; i++)
			if(buf[i] == '\n')
				done = 1;
			else if(n < max-1)
				pass[n++] = buf[i];
	}
	crypto_wipe(buf, sizeof buf);
	notify(nil);
	if(n >= 0)
		pass[n] = 0;
	fprint(cons, "\n");
	if(ctl >= 0){
		fprint(ctl, "echo %s", echo);
		fprint(ctl, "history %s", hist);
		close(ctl);
	}
	close(cons);
	return n;
}

/* priv from a sealed line, asking for the passphrase: Tries tries; giving up ends tinderbox */
static void
unseal(char **f)
{
	char pass[Maxpass];
	int i, r;

	if(openkey(f, nil) < 0)
		sysfatal("%s/machine: not a key this tinderbox knows", store);
	for(i = 0; i < Tries; i++){
		if(readpass("passphrase for this machine's key: ", pass, sizeof pass) <= 0){
			fprint(2, "tinderbox: no passphrase: no sealed links\n");
			exits("no passphrase");
		}
		r = openkey(f, pass);
		crypto_wipe(pass, sizeof pass);
		if(r == 0)
			return;
		fprint(2, "tinderbox: that isn't the passphrase\n");
	}
	sysfatal("no key: the passphrase was wrong %d times", Tries);
}

/*
 * The line in machine, or in machine.new if a change of passphrase was cut
 * short after machine went: its fields, into buf, or 0 if there's neither.
 */
static int
readkey(char *buf, int max, char **f, int nf)
{
	if(readfile("machine", buf, max) == nil && readfile("machine.new", buf, max) == nil)
		return 0;
	return tokenize(buf, f, nf);
}

/* line as machine: written beside it, then put in its place, so that one or the other is whole */
static int
keepkey(char *line)
{
	char path[256];
	Dir d;

	if(writefile("machine.new", line, 0600) < 0)
		return -1;
	snprint(path, sizeof path, "%s/machine", store);
	remove(path);
	snprint(path, sizeof path, "%s/machine.new", store);
	nulldir(&d);
	d.name = "machine";
	return dirwstat(path, &d);
}

/* the machine's key: the store's (asking for its passphrase if it's sealed), or a new one, kept there if it can be */
static void
loadkey(void)
{
	char buf[512], *f[7], *line;
	int n, fd;

	if((n = readkey(buf, sizeof buf, f, nelem(f))) != 0){
		if(n == 2 && strcmp(f[0], "clear") == 0 && dec16(priv, Keylen, f[1], strlen(f[1])) == Keylen)
			;
		else if(n == 6 && strcmp(f[0], "argon2id") == 0)
			unseal(f);
		else
			sysfatal("%s/machine: not a key this tinderbox knows", store);
		keptkey = 1;
	}else{
		if(genrandom(priv, Keylen) < 0)
			sysfatal("genrandom: %r");
		if((fd = create(store, OREAD, DMDIR|0700)) >= 0)	/* the first time: /adm/keys */
			close(fd);
		line = keyline(nil);
		keptkey = keepkey(line) == 0;
		crypto_wipe(line, strlen(line));
		free(line);
		if(!keptkey)
			fprint(2, "tinderbox: can't keep the key in %s: it and the pairings made go when tinderbox does\n", store);
	}
	crypto_wipe(buf, sizeof buf);
	crypto_x25519_public_key(pub, priv);
}

/* -p: the store's key sealed under a new passphrase, or in the clear with none */
static void
newpass(void)
{
	char pass[Maxpass], again[Maxpass], *line;

	loadkey();
	if(!keptkey)
		sysfatal("no key in %s to seal", store);
	if(readpass("new passphrase (none to keep it in the clear): ", pass, sizeof pass) < 0)
		exits("no passphrase");
	if(pass[0] != 0){
		if(readpass("again: ", again, sizeof again) < 0)
			exits("no passphrase");
		if(strcmp(pass, again) != 0)
			sysfatal("the two weren't the same: nothing changed");
	}
	line = keyline(pass);
	crypto_wipe(pass, sizeof pass);
	crypto_wipe(again, sizeof again);
	if(line == nil)
		sysfatal("can't seal the key: %r");
	if(keepkey(line) < 0)
		sysfatal("can't keep the key in %s: %r", store);
	print("%s\n", line[0] == 'c' ? "the key is kept in the clear" : "the key is sealed under the passphrase");
	crypto_wipe(line, strlen(line));
	free(line);
	exits(nil);
}

static void
loadsysname(void)
{
	char buf[64];
	int fd, n;

	strcpy(sysname, "torch");
	if((fd = open("/dev/sysname", OREAD)) < 0)
		return;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if(n <= 0)
		return;
	buf[n] = 0;
	if(buf[n-1] == '\n')
		buf[n-1] = 0;
	if(goodname(buf))
		strcpy(sysname, buf);
}

/*
 * The conversations. In XX each message after the first carries its
 * sender's name; nothing else does. An error kills the conversation.
 */
static char*
convfail(Conv *c, char *err)
{
	crypto_wipe(c, sizeof *c);
	c->state = Cdead;
	return err;
}

/* the next message this end sends, or the end */
static char*
convnext(Conv *c)
{
	uchar *pay;
	int n;

	if(noisedone(&c->ns)){
		noisesplit(&c->ns, &c->send, &c->recv);
		c->state = Cdone;
		return nil;
	}
	pay = (uchar*)sysname;
	n = c->pattern == Noisexx && c->ns.msg > 0 ? strlen(sysname) : 0;
	c->nout = noisewrite(&c->ns, pay, n, c->out, sizeof c->out);
	if(c->nout < 0)
		return convfail(c, "handshake failed");
	c->state = Csend;
	return nil;
}

static char*
convstart(Conv *c, char *s)
{
	char *f[4];
	Peer *p;
	int n, initiator;

	n = tokenize(s, f, nelem(f));
	memset(c, 0, sizeof *c);
	if(n < 2 || (strcmp(f[0], "call") != 0 && strcmp(f[0], "answer") != 0))
		return convfail(c, "bad rpc");
	initiator = strcmp(f[0], "call") == 0;
	if(strcmp(f[1], "xx") == 0 && n == 2)
		c->pattern = Noisexx;
	else if(strcmp(f[1], "kk") == 0 && n == 2+initiator)
		c->pattern = Noisekk;
	else
		return convfail(c, "bad rpc");
	if(c->pattern == Noisekk && !initiator){
		c->firstkk = 1;
		c->state = Crecv;
		return nil;
	}
	p = nil;
	if(c->pattern == Noisekk){
		if((p = findpeer(f[2])) == nil)
			return convfail(c, "not a paired machine");
		strcpy(c->name, p->name);
	}
	if(noiseinit(&c->ns, c->pattern, initiator, prologue, sizeof prologue - 1, priv, p != nil ? p->key : nil) < 0)
		return convfail(c, "handshake failed");
	if(!initiator){
		c->state = Crecv;
		return nil;
	}
	return convnext(c);
}

/* answering kk: the peer whose key opens the first message */
static char*
convwho(Conv *c, uchar *msg, int n)
{
	uchar pay[Maxmsg];
	int i;

	for(i = 0; i < npeers; i++){
		if(noiseinit(&c->ns, Noisekk, 0, prologue, sizeof prologue - 1, priv, peers[i].key) < 0)
			break;
		if(noiseread(&c->ns, msg, n, pay, sizeof pay) >= 0){
			strcpy(c->name, peers[i].name);
			c->firstkk = 0;
			return convnext(c);
		}
	}
	return convfail(c, "not a paired machine");
}

static char*
convrecv(Conv *c, char *s, int len)
{
	uchar msg[Maxmsg], pay[Maxmsg];
	int n, k;

	if(c->state != Crecv)
		return convfail(c, "not waiting for a message");
	if(len < 5 || strncmp(s, "recv ", 5) != 0)
		return convfail(c, "bad rpc");
	n = dec16(msg, sizeof msg, s+5, len-5);
	if(n < 0)
		return convfail(c, "bad rpc");
	if(c->firstkk)
		return convwho(c, msg, n);
	k = noiseread(&c->ns, msg, n, pay, sizeof pay - 1);
	if(k < 0)
		return convfail(c, "handshake failed");
	if(c->pattern == Noisexx && k > 0){
		pay[k] = 0;
		if(!goodname((char*)pay))
			return convfail(c, "the other end's name is bad");
		strcpy(c->name, (char*)pay);
	}
	return convnext(c);
}

static char*
convread(Conv *c, char *buf, int max)
{
	char key[2*Keylen+1], hash[2*Hashlen+1], sk[2*Keylen+1], rk[2*Keylen+1];

	if(max < 8)
		return "read too short";
	switch(c->state){
	case Csend:
		strcpy(buf, "send ");
		if(enc16(buf+5, max-5, c->out, c->nout) < 0)
			return "read too short";
		if(noisedone(&c->ns))
			convnext(c);
		else
			c->state = Crecv;
		return nil;
	case Crecv:
		strcpy(buf, "recv");
		return nil;
	case Cdone:
		enc16(key, sizeof key, c->ns.rs, Keylen);
		enc16(hash, sizeof hash, c->ns.h, Hashlen);
		enc16(sk, sizeof sk, c->send.k, Keylen);
		enc16(rk, sizeof rk, c->recv.k, Keylen);
		if(snprint(buf, max, "done %s %s %s %s %s", c->name[0] != 0 ? c->name : "unnamed", key, hash, sk, rk) >= max-1)
			return "read too short";
		crypto_wipe(sk, sizeof sk);
		crypto_wipe(rk, sizeof rk);
		return nil;
	}
	return "no handshake started";
}

static char*
ctl(char *s)
{
	char *f[5], *err;
	uchar key[Keylen];
	Peer *p;
	int n;

	n = tokenize(s, f, nelem(f));
	if(n >= 3 && n <= 4 && strcmp(f[0], "add") == 0){
		if(dec16(key, Keylen, f[2], strlen(f[2])) != Keylen)
			return "bad key";
		if((err = addpeer(f[1], key, n == 4 ? f[3] : "default")) != nil)
			return err;
		return savepeers();
	}
	if(n == 2 && strcmp(f[0], "del") == 0){
		if((p = findpeer(f[1])) == nil)
			return "not a paired machine";
		*p = peers[--npeers];
		memset(&peers[npeers], 0, sizeof peers[npeers]);
		return savepeers();
	}
	return "bad ctl";
}

static void
fillstat(Dir *d, int q)
{
	memset(d, 0, sizeof *d);
	d->qid = (Qid){q, 0, q == Qroot ? QTDIR : QTFILE};
	d->mode = q == Qroot ? DMDIR|0500 : q == Qkey || q == Qpeers ? 0400 : q == Qctl ? 0200 : 0600;
	d->atime = d->mtime = time(nil);
	d->name = names[q];
	d->uid = d->gid = d->muid = "torch";
}

static int
dirgen(int n, Dir *d, void *aux)
{
	USED(aux);
	if(n+1 >= Nqid)
		return -1;
	fillstat(d, n+1);
	return 0;
}

static void
fsattach(Req *r)
{
	r->ofcall.qid = (Qid){Qroot, 0, QTDIR};
	respond(r, nil);
}

static char*
fsclone(Fid *old, Fid *new)
{
	USED(old);
	new->aux = nil;
	return nil;
}

static char*
fswalk1(Fid *fid, char *name, Qid *qid)
{
	int i;

	if(!(fid->qid.type & QTDIR))
		return "not a directory";
	if(strcmp(name, "..") == 0){
		*qid = (Qid){Qroot, 0, QTDIR};
		return nil;
	}
	for(i = 1; i < Nqid; i++)
		if(strcmp(name, names[i]) == 0){
			*qid = (Qid){i, 0, QTFILE};
			return nil;
		}
	return "file does not exist";
}

static void
fsopen(Req *r)
{
	int q, m;

	q = r->fid->qid.path;
	m = r->ifcall.mode & 3;
	if(((q == Qkey || q == Qpeers || q == Qroot) && m != OREAD) || (q == Qctl && m != OWRITE)){
		respond(r, "permission denied");
		return;
	}
	if(q == Qrpc)
		r->fid->aux = emalloc9p(sizeof(Conv));
	respond(r, nil);
}

static void
fsdestroyfid(Fid *fid)
{
	if(fid->aux != nil){
		crypto_wipe(fid->aux, sizeof(Conv));
		free(fid->aux);
	}
}

static void
fsread(Req *r)
{
	char buf[Rpclen], hex[2*Keylen+1], *s, *err;

	switch((int)r->fid->qid.path){
	case Qroot:
		dirread9p(r, dirgen, nil);
		respond(r, nil);
		return;
	case Qkey:
		enc16(hex, sizeof hex, pub, Keylen);
		snprint(buf, sizeof buf, "%s %s\n", sysname, hex);
		readstr(r, buf);
		respond(r, nil);
		return;
	case Qpeers:
		s = peerstext();
		readstr(r, s);
		free(s);
		respond(r, nil);
		return;
	case Qrpc:
		/* as much as the read can take, so one too short fails before the conversation moves on */
		err = convread(r->fid->aux, buf, r->ifcall.count < sizeof buf ? (int)r->ifcall.count + 1 : (int)sizeof buf);
		if(err == nil){
			r->ofcall.count = strlen(buf);
			memmove(r->ofcall.data, buf, r->ofcall.count);
		}
		crypto_wipe(buf, sizeof buf);
		respond(r, err);
		return;
	}
	respond(r, "permission denied");
}

static void
fswrite(Req *r)
{
	char buf[Rpclen], *err;
	Conv *c;
	int n;

	n = r->ifcall.count;
	if(n >= Rpclen){
		respond(r, "write too long");
		return;
	}
	memmove(buf, r->ifcall.data, n);
	buf[n] = 0;
	while(n > 0 && buf[n-1] == '\n')
		buf[--n] = 0;
	switch((int)r->fid->qid.path){
	case Qctl:
		err = ctl(buf);
		break;
	case Qrpc:
		c = r->fid->aux;
		if(c->state == Cnew || c->state == Cdead || c->state == Cdone)
			err = convstart(c, buf);
		else
			err = convrecv(c, buf, n);
		break;
	default:
		err = "permission denied";
	}
	if(err == nil)
		r->ofcall.count = r->ifcall.count;
	respond(r, err);
}

static void
fsstat(Req *r)
{
	fillstat(&r->d, r->fid->qid.path);
	respond(r, nil);
}

static Srv fs = {
	.attach = fsattach,
	.clone = fsclone,
	.walk1 = fswalk1,
	.open = fsopen,
	.read = fsread,
	.write = fswrite,
	.stat = fsstat,
	.destroyfid = fsdestroyfid,
};

void
main(int argc, char **argv)
{
	char *name, *mtpt;
	int setpass;

	argv0 = "tinderbox";
	setpass = 0;
	name = "tinderbox";
	mtpt = "/n/keys";
	ARGBEGIN{
	case 'k':
		store = EARGF(usage());
		break;
	case 's':
		name = EARGF(usage());
		break;
	case 'm':
		mtpt = EARGF(usage());
		break;
	case 'p':
		setpass = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc != 0)
		usage();
	if(setpass)
		newpass();
	loadsysname();
	loadkey();
	loadpeers();
	postmountsrv(&fs, name, mtpt, MREPL);
	exits(nil);
}
