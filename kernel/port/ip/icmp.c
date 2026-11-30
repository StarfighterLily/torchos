#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "net.h"
#include "ip.h"

/*
 * ICMP (RFC 792): echoes answered, errors told to whoever they're about,
 * and conversations for ping. A conversation's data is ICMP messages, from
 * the type on: what's written must be an echo request, whose identifier
 * (the conversation's local port) and checksum are filled in; what's read
 * is the answers with that identifier, and errors about what it sent.
 */

enum {
	Hdrlen	= 8,
	Echoreply = 0,
	Unreach	= 3,
	Echo	= 8,
	Exceeded = 11,
	Param	= 12,

	Cfragneeded = 4,
	Quote	= 8,		/* bytes of what it's about, after its IP header */
	Errors	= 20,		/* sent a second, at most, and echoes answered */
	Echoes	= 1000,
};

static struct {
	u64	in, out;
	u64	bad;
	u64	echoes;
	u64	limited;	/* not sent, there having been enough */
} stats;

/* so many of something a second */
static int
limited(int *n, u64 *since, int max)
{
	u64 now;

	now = ipnow();
	if(now - *since >= 1000){
		*since = now;
		*n = 0;
	}
	if((*n)++ < max)
		return 0;
	stats.limited++;
	return 1;
}

static void
output(Block *b, u32 src, u32 dst, int ttl)
{
	hnputs(b->rp+2, 0);
	hnputs(b->rp+2, ipcksum(b->rp, BLEN(b), 0));
	stats.out++;
	ipoput(b, Pticmp, src, dst, ttl, 0);
}

void
icmpunreach(Ipin *in, Block *b, int type, int code)
{
	static int n;
	static u64 since;
	Block *nb;
	usize k, hl;

	if(in->bcast || in->src == 0 || IPLOOP(in->src) != IPLOOP(in->dst))
		return;
	hl = (in->hdr[0] & 0xf) * 4;
	/* not about an error, or there'd be no end of them (RFC 1122, 3.2.2) */
	if(in->hdr[9] == Pticmp && BLEN(b) > 0 && b->rp[0] != Echo && b->rp[0] != Echoreply)
		return;
	if(limited(&n, &since, Errors))
		return;
	k = BLEN(b) < Quote ? BLEN(b) : Quote;
	if((nb = blockalloc(Hdrlen + hl + k)) == nil)
		return;
	memset(nb->wp, 0, Hdrlen);
	nb->wp[0] = type;
	nb->wp[1] = code;
	nb->wp += Hdrlen;
	memmove(nb->wp, in->hdr, hl);
	nb->wp += hl;
	memmove(nb->wp, b->rp, k);
	nb->wp += k;
	output(nb, in->dst, in->src, Ttl);
}

/* the conversation whose echoes have this identifier, to or from raddr */
static Conv*
find(u16 id, u32 raddr)
{
	Conv *c;
	int i;

	for(i = 0; i < icmpproto.nconv; i++){
		c = icmpproto.conv[i];
		if(c != nil && c->state == Cconnected && c->lport == id && c->raddr == raddr)
			return c;
	}
	return nil;
}

static void
echo(Ipin *in, Block *b)
{
	static int n;
	static u64 since;

	if(in->bcast || limited(&n, &since, Echoes)){
		blockfree(b);
		return;
	}
	stats.echoes++;
	b->rp[0] = Echoreply;
	output(b, in->dst, in->src, Ttl);
}

/* what an error is about, which is one of ours */
static void
about(Ipin *in, Block *b)
{
	Proto **pp, *pr;
	char *err;
	uchar *p;
	Ipin sent;
	Conv *c;
	int hl, n, mtu, type, code, hard;

	type = b->rp[0];
	code = b->rp[1];
	p = b->rp + Hdrlen;
	n = BLEN(b) - Hdrlen;
	if(n < Iphdrlen || p[0]>>4 != 4 || (hl = (p[0] & 0xf) * 4) < Iphdrlen || n < hl + Quote)
		return;
	memset(&sent, 0, sizeof sent);
	sent.ifc = in->ifc;
	sent.hdr = p;
	sent.src = nhgetl(p+12);
	sent.dst = nhgetl(p+16);
	if(!ipself(sent.src))
		return;
	mtu = 0;
	/* RFC 9293, 3.9.2.2: no protocol, no port and a parameter are for good, the rest may pass */
	hard = type == Param || (type == Unreach && (code == 2 || code == 3));
	err = "host unreachable";
	if(type == Exceeded)
		err = "time exceeded";
	else if(type == Param)
		err = "bad ip parameter";
	else if(code == Cfragneeded){
		mtu = nhgets(b->rp + 6);
		err = nil;
	}else if(code == 3)
		err = "connection refused";
	else if(code == 2)
		err = "protocol unreachable";
	else if(code == 0 || code == 6)
		err = "network unreachable";
	if(p[9] == Pticmp){
		if(p[hl] == Echo && (c = find(nhgets(p + hl + 4), sent.dst)) != nil && (b = blockcopy(b)) != nil)
			rxput(c, b);
		return;
	}
	for(pp = protos; (pr = *pp) != nil; pp++)
		if(pr->num == p[9] && pr->unreach != nil)
			pr->unreach(&sent, p + hl, n - hl, err, hard, mtu);
}

static void
input(Ipin *in, Block *b)
{
	Conv *c;

	stats.in++;
	if(BLEN(b) < Hdrlen || ipcksum(b->rp, BLEN(b), 0) != 0){
		stats.bad++;
		blockfree(b);
		return;
	}
	switch(b->rp[0]){
	case Echo:
		echo(in, b);
		return;
	case Echoreply:
		if((c = find(nhgets(b->rp+4), in->src)) != nil){
			rxput(c, b);
			return;
		}
		break;
	case Unreach:
	case Exceeded:
	case Param:
		about(in, b);
		break;
	}
	blockfree(b);
}

static int
status(Conv *c, char *buf, int n)
{
	return snprint(buf, n, "%s qin %lu\n", c->state == Cconnected ? "Connected" : "Closed", c->rx.bytes);
}

static long
icmpwrite(Conv *c, void *buf, long n)
{
	Block *b;

	if(n < Hdrlen || n > Ipmax - Iphdrlen)
		error("an ICMP message is 8 bytes or more");
	if((b = blockalloc(n)) == nil)
		error(Enomem);
	if(waserror()){
		blockfree(b);
		nexterror();
	}
	memmove(b->wp, buf, n);
	b->wp += n;
	if(b->rp[0] != Echo)
		error("only echo requests may be sent");
	poperror();
	qlock(&iplock);
	if(c->state != Cconnected){
		qunlock(&iplock);
		blockfree(b);
		error("not connected");
	}
	hnputs(b->rp+4, c->lport);
	output(b, c->laddr, c->raddr, c->ttl);
	qunlock(&iplock);
	return n;
}

static int
icmpstats(char *buf, int n)
{
	return snprint(buf, n, "in %llu\nout %llu\nbad %llu\nechoes answered %llu\nlimited %llu\n",
		stats.in, stats.out, stats.bad, stats.echoes, stats.limited);
}

Proto icmpproto = {
	.name = "icmp",
	.num = Pticmp,
	.help = "connect address!0 [id]\nttl N\n",
	.create = rxcreate,
	.destroy = rxdestroy,
	.read = rxread,
	.write = icmpwrite,
	.status = status,
	.stats = icmpstats,
	.input = input,
};
