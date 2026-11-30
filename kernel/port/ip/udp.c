#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "net.h"
#include "ip.h"

/*
 * UDP (RFC 768). A conversation that's connected is given what its other
 * end sends; one that's announced, what comes to its port from anywhere.
 * Each write is a datagram and each read one, as much of it as fits. With
 * headers, 52 bytes go before each (Plan 9's Udphdr): the addresses of the
 * other end, of this one and of the interface, 16 bytes each as IPv6 would
 * write them (RFC 4291, 2.5.5.2), then the two ports.
 */

enum {
	Hdrlen	= 8,
};

static struct {
	u64	in, out;
	u64	bad;
	u64	noport;
} stats;

static Conv*
find(u32 laddr, u16 lport, u32 raddr, u16 rport)
{
	Conv *c, *ann;
	int i;

	ann = nil;
	for(i = 0; i < udpproto.nconv; i++){
		c = udpproto.conv[i];
		if(c == nil || c->lport != lport || (c->laddr != 0 && c->laddr != laddr))
			continue;
		if(c->state == Cconnected && c->raddr == raddr && c->rport == rport)
			return c;
		/* the one announced on this address before the one on all of them */
		if(c->state == Cannounced && (ann == nil || c->laddr != 0))
			ann = c;
	}
	return ann;
}

static uchar*
putaddr(uchar *p, u32 a)
{
	memset(p, 0, 12);
	if(a != 0)
		p[10] = p[11] = 0xff;
	hnputl(p+12, a);
	return p+16;
}

static void
input(Ipin *in, Block *b)
{
	u16 sport, dport;
	uchar *p;
	Conv *c;
	u32 sum, dst;
	usize n;

	stats.in++;
	p = b->rp;
	if(BLEN(b) < Hdrlen || (n = nhgets(p+4)) < Hdrlen || n > BLEN(b))
		goto bad;
	b->wp = b->rp + n;
	sum = pseudosum(in->src, in->dst, Ptudp, n);
	if(nhgets(p+6) != 0 && ipcksum(p, n, sum) != 0)
		goto bad;
	sport = nhgets(p);
	dport = nhgets(p+2);
	c = find(in->dst, dport, in->src, sport);
	if(c == nil && in->bcast)
		c = find(0, dport, in->src, sport);
	if(c == nil){
		stats.noport++;
		icmpunreach(in, b, 3, 3);
		blockfree(b);
		return;
	}
	b->rp += Hdrlen;
	if(c->headers){
		/* a broadcast's answer comes from an address of ours */
		dst = in->bcast ? ifcsrc(in->ifc, in->src) : in->dst;
		p = blockpush(b, Headers);
		memset(p, 0, Headers);
		p = putaddr(p, in->src);
		p = putaddr(p, dst);
		p = putaddr(p, ifcsrc(in->ifc, in->src));
		hnputs(p, sport);
		hnputs(p+2, dport);
	}
	rxput(c, b);
	return;
bad:
	stats.bad++;
	blockfree(b);
}

static void
unreach(Ipin *sent, uchar *p, int n, char *err, int hard, int mtu)
{
	Conv *c;

	USED(n);
	USED(hard);
	USED(mtu);
	c = find(sent->src, nhgets(p), sent->dst, nhgets(p+2));
	if(c == nil || c->state != Cconnected || err == nil)
		return;
	c->err = err;		/* the next read says so, once */
	wakeup(&c->rr);
}

static void
announce(Conv *c)
{
	USED(c);
}

/* an address as headers has it */
static u32
getaddr(uchar *p)
{
	int i;

	for(i = 0; i < 10; i++)
		if(p[i] != 0)
			error("not an IPv4 address");
	return nhgetl(p+12);
}

static long
udpwrite(Conv *c, void *buf, long n)
{
	u16 lport, rport;
	u32 laddr, raddr;
	Block *b;
	uchar *p;
	usize len;
	long hdr;

	hdr = c->headers ? Headers : 0;
	if(n < hdr || n - hdr > Ipmax - Iphdrlen - Hdrlen)
		error("too long for a datagram");
	if((b = blockalloc(n)) == nil)
		error(Enomem);
	if(waserror()){
		blockfree(b);
		nexterror();
	}
	memmove(b->wp, buf, n);
	b->wp += n;
	qlock(&iplock);
	if(waserror()){
		qunlock(&iplock);
		nexterror();
	}
	laddr = c->laddr;
	raddr = c->raddr;
	lport = c->lport;
	rport = c->rport;
	if(c->state == Cidle || (hdr == 0 && c->state != Cconnected))
		error("not connected");
	if(hdr != 0 && c->state != Cconnected){
		p = b->rp;
		raddr = getaddr(p);
		if(getaddr(p+16) != 0 && ipself(getaddr(p+16)))
			laddr = getaddr(p+16);
		rport = nhgets(p+48);
	}
	b->rp += hdr;
	if(laddr == 0)
		laddr = ipsrc(raddr);
	if(raddr == 0 || rport == 0 || laddr == 0)
		error("no route");
	p = blockpush(b, Hdrlen);
	len = BLEN(b);
	hnputs(p, lport);
	hnputs(p+2, rport);
	hnputs(p+4, len);
	hnputs(p+6, 0);
	hnputs(p+6, ipcksum(p, len, pseudosum(laddr, raddr, Ptudp, len)));
	if(nhgets(p+6) == 0)
		hnputs(p+6, 0xffff);	/* 0 would say there's none */
	stats.out++;
	poperror();
	poperror();
	if(ipoput(b, Ptudp, laddr, raddr, c->ttl, 0) < 0){
		qunlock(&iplock);
		error("no route");
	}
	qunlock(&iplock);
	return n;
}

static int
status(Conv *c, char *buf, int n)
{
	static char *names[] = {"Closed", "Announced", "Open"};

	return snprint(buf, n, "%s qin %lu\n", names[c->state], c->rx.bytes);
}

static int
ctl(Conv *c, int nf, char **f)
{
	if(nf != 1 || strcmp(f[0], "headers") != 0)
		return -1;
	c->headers = 1;
	return 0;
}

static int
ctlstate(Conv *c, char *buf, int n)
{
	return c->headers ? snprint(buf, n, "headers\n") : 0;
}

static int
udpstats(char *buf, int n)
{
	return snprint(buf, n, "in %llu\nout %llu\nbad %llu\nno port %llu\n", stats.in, stats.out, stats.bad, stats.noport);
}

Proto udpproto = {
	.name = "udp",
	.num = Ptudp,
	.help = "connect address!port [localport]\nannounce [address!]port\nheaders\nttl N\n",
	.create = rxcreate,
	.destroy = rxdestroy,
	.announce = announce,
	.read = rxread,
	.write = udpwrite,
	.status = status,
	.ctl = ctl,
	.ctlstate = ctlstate,
	.stats = udpstats,
	.input = input,
	.unreach = unreach,
};
