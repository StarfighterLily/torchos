#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "net.h"
#include "ip.h"
#include "tcb.h"

/*
 * TCP's conversations, over the engine (tcb.c): headers and checksums,
 * which connection a segment is for, the programs that read, write, dial
 * and listen, and the timers. A call that comes to an announced port makes
 * a conversation at once, which listen gives out when it's connected.
 *
 * A conversation stays until TCP has done with it, after whoever had it
 * open has gone: closing, then in Time_wait, its buffers given back.
 */

enum {
	Hdrlen	= 20,
	Optend	= 0,
	Optnop	= 1,
	Optmss	= 2,
	Optwscale = 3,
	Optts	= 8,
	Maxopts	= 40,

	Backlog	= 64,		/* calls not taken yet, a listener */
};

static struct {
	u64	in, out;
	u64	bad;		/* damaged */
	u64	retrans;	/* of conversations that have ended */
	u64	opens, calls;
	u64	resets;		/* sent, for what no conversation knows of */
	u64	dropped;	/* calls, there being too many */
} stats;

static u64 callno;
static u32 secret[8];

void*
tcpbufalloc(u32 n)
{
	void *p;
	int big, r;

	/* commit may empty the caches, which is the big lock's business */
	big = up->big;
	if(!big)
		biglock();
	r = commit(n >> PGSHIFT);
	if(!big)
		bigunlock();
	if(r < 0)
		return nil;
	p = malloc(n);
	if(p == nil)
		uncommit(n >> PGSHIFT);
	return p;
}

void
tcpbuffree(void *p, u32 n)
{
	free(p);
	uncommit(n >> PGSHIFT);
}

/*
 * Where a connection's numbering begins (RFC 6528): the same ends soon
 * again carry on past where they were, and nobody else can tell where.
 */
static u32
isn(u32 laddr, u16 lport, u32 raddr, u16 rport)
{
	static int made;
	u32 nonce[3], out[16];

	if(!made){
		randomread((uchar*)secret, sizeof secret);
		made = 1;
	}
	nonce[0] = laddr;
	nonce[1] = raddr;
	nonce[2] = (u32)lport << 16 | rport;
	chachablock(secret, 0, nonce, out);
	return out[0] + (u32)(archns() / 4000);
}

/* the most one segment to raddr may carry: what its interface does */
static int
mssto(u32 raddr)
{
	Ipifc *f;
	u32 next;

	if(ipself(raddr))
		return Loopmtu - Iphdrlen - Hdrlen;
	f = iproute(raddr, &next);
	return (f != nil ? f->mtu : 576) - Iphdrlen - Hdrlen;
}

/* s to raddr; b is its data, with room before it */
static void
output(Tcpseg *s, Block *b, u32 laddr, u16 lport, u32 raddr, u16 rport, int ttl)
{
	uchar opts[Maxopts], *o, *p;
	usize n;

	o = opts;
	if(s->flags & Fsyn){
		*o++ = Optmss;
		*o++ = 4;
		hnputs(o, s->mss);
		o += 2;
		if(s->wscale >= 0){
			*o++ = Optnop;
			*o++ = Optwscale;
			*o++ = 3;
			*o++ = s->wscale;
		}
	}
	if(s->ts){
		*o++ = Optnop;
		*o++ = Optnop;
		*o++ = Optts;
		*o++ = 10;
		hnputl(o, s->tsval);
		hnputl(o+4, s->tsecr);
		o += 8;
	}
	n = o - opts;
	memmove(blockpush(b, n), opts, n);
	p = blockpush(b, Hdrlen);
	hnputs(p, lport);
	hnputs(p+2, rport);
	hnputl(p+4, s->seq);
	hnputl(p+8, s->ack);
	p[12] = (Hdrlen + n) / 4 << 4;
	p[13] = s->flags;
	hnputs(p+14, s->wnd);
	hnputs(p+16, 0);
	hnputs(p+18, 0);
	hnputs(p+16, ipcksum(p, BLEN(b), pseudosum(laddr, raddr, Pttcp, BLEN(b))));
	stats.out++;
	ipoput(b, Pttcp, laddr, raddr, ttl, 1);
}

void
tcpsend(Tcb *t, Tcpseg *s)
{
	Block *b;
	Conv *c;

	c = t->aux;
	if((b = blockalloc(s->len)) == nil)
		return;			/* lost, as far as the engine knows */
	if(s->len > 0)
		tcbcopy(t, s, b->wp);
	b->wp += s->len;
	output(s, b, c->laddr, c->lport, c->raddr, c->rport, c->ttl);
}

/* a reset for a segment nobody here has an idea of (3.10.7.1) */
static void
refuse(Ipin *in, Tcpseg *s, u16 sport, u16 dport)
{
	Tcpseg r;
	Block *b;

	if((s->flags & Frst) || in->bcast || (b = blockalloc(0)) == nil)
		return;
	memset(&r, 0, sizeof r);
	r.wscale = -1;
	r.flags = Frst;
	if(s->flags & Fack)
		r.seq = s->ack;
	else{
		r.flags |= Fack;
		r.ack = s->seq + s->len + ((s->flags & Fsyn) != 0) + ((s->flags & Ffin) != 0);
	}
	stats.resets++;
	output(&r, b, in->dst, dport, in->src, sport, Ttl);
}

/* the segment in b, checked; -1 if it's damaged */
static int
parse(Ipin *in, Block *b, Tcpseg *s)
{
	uchar *p, *o, *e;
	int hl, n;

	p = b->rp;
	if(BLEN(b) < Hdrlen || (hl = (p[12]>>4) * 4) < Hdrlen || (usize)hl > BLEN(b))
		return -1;
	if(ipcksum(p, BLEN(b), pseudosum(in->src, in->dst, Pttcp, BLEN(b))) != 0)
		return -1;
	memset(s, 0, sizeof *s);
	s->seq = nhgetl(p+4);
	s->ack = nhgetl(p+8);
	s->flags = p[13];
	s->wnd = nhgets(p+14);
	s->wscale = -1;
	s->data = p + hl;
	s->len = BLEN(b) - hl;
	for(o = p + Hdrlen, e = p + hl; o < e; o += n){
		if(*o == Optend)
			break;
		if(*o == Optnop){
			n = 1;
			continue;
		}
		if(o+1 >= e || (n = o[1]) < 2 || n > e - o)
			break;
		if(*o == Optmss && n == 4)
			s->mss = nhgets(o+2);
		else if(*o == Optwscale && n == 3 && (s->flags & Fsyn))
			s->wscale = o[2];
		else if(*o == Optts && n == 10){
			s->ts = 1;
			s->tsval = nhgetl(o+2);
			s->tsecr = nhgetl(o+6);
		}
	}
	return 0;
}

static Conv*
find(u32 laddr, u16 lport, u32 raddr, u16 rport)
{
	Conv *c, *ann;
	int i;

	ann = nil;
	for(i = 0; i < tcpproto.nconv; i++){
		c = tcpproto.conv[i];
		if(c == nil || c->lport != lport || (c->laddr != 0 && c->laddr != laddr))
			continue;
		if(c->t != nil && c->state == Cconnected && c->raddr == raddr && c->rport == rport){
			if(c->t->state != Tclosed)
				return c;
		}else if(c->state == Cannounced && (ann == nil || c->laddr != 0))
			ann = c;
	}
	return ann;
}

static int
readable(void *v)
{
	Tcb *t;

	t = ((Conv*)v)->t;
	return t == nil || t->rw != t->rr || t->eof || t->state == Tclosed;
}

static int
writable(void *v)
{
	Tcb *t;

	t = ((Conv*)v)->t;
	return t == nil || t->state == Tclosed || t->fin || (t->sbuf != nil && t->ssize - (t->sw - t->sr) >= t->ssize/2);
}

static int
connected(void *v)
{
	Tcb *t;

	t = ((Conv*)v)->t;
	return t == nil || t->state == Tclosed || t->state >= Testab;
}

/* something has happened to c: whoever waits for it is told, and the timers; it may go, if it's over */
static void
kick(Conv *c)
{
	Tcb *t;

	t = c->t;
	if(t->state == Tclosed)
		c->err = t->err;	/* before whoever wants to know is woken */
	if(t->state >= Testab && c->listener != nil && !c->arrived){
		c->arrived = 1;
		c->callno = ++callno;
		stats.calls++;
		c->listener->ring = 1;
		wakeup(&c->listener->lr);
	}
	if(readable(c))
		wakeup(&c->rr);
	if(writable(c))
		wakeup(&c->wr);
	if(connected(c))
		wakeup(&c->cr);
	ipwake(tcbdue(t));
	if(t->state == Ttimewait && c->inuse == 0)
		tcbfree(t);
	if(t->state == Tclosed)
		convfree(c);
}

/* a listener's: how many of its calls nobody's taken, and the oldest that isn't connected */
static int
waiting(Conv *l, Conv **half)
{
	Conv *c;
	int i, n;

	n = 0;
	*half = nil;
	for(i = 0; i < tcpproto.nconv; i++){
		c = tcpproto.conv[i];
		if(c == nil || c->listener != l)
			continue;
		n++;
		if(!c->arrived && (*half == nil || c->callno < (*half)->callno))
			*half = c;
	}
	return n;
}

/* a SYN for an announced port */
static void
call(Conv *l, Ipin *in, Tcpseg *s, u16 sport, u16 dport)
{
	Conv *c, *half;
	Tcb *t;

	if(in->bcast || in->src == 0 || sport == 0)
		return;
	if(waiting(l, &half) >= Backlog){
		stats.dropped++;
		if(half == nil)
			return;
		/* without a word: its SYN may well have been forged */
		half->t->state = Tclosed;
		half->listener = nil;
		kick(half);
	}
	if(waserror())
		return;				/* there's no room: it'll ask again */
	c = newconv(&tcpproto);
	poperror();
	t = c->t;
	c->state = Cconnected;
	c->laddr = in->dst;
	c->lport = dport;
	c->raddr = in->src;
	c->rport = sport;
	c->ttl = l->ttl;
	c->listener = l;
	c->callno = ++callno;
	tcbinit(t, isn(c->laddr, c->lport, c->raddr, c->rport), mssto(c->raddr));
	t->aux = c;
	t->nagle = l->t->nagle;
	t->keep = l->t->keep;
	tcbaccept(t, s, ipnow());
	kick(c);
}

static void
input(Ipin *in, Block *b)
{
	u16 sport, dport;
	Tcpseg s;
	Conv *c;

	stats.in++;
	if(parse(in, b, &s) < 0){
		stats.bad++;
		blockfree(b);
		return;
	}
	sport = nhgets(b->rp);
	dport = nhgets(b->rp+2);
	c = find(in->dst, dport, in->src, sport);
	if(c != nil && c->state == Cconnected && c->t->state == Ttimewait && (s.flags & (Fsyn|Fack|Frst)) == Fsyn &&
	   seqgt(s.seq, c->t->rnxt)){
		/* the same ends, beginning again (3.6.1) */
		c->t->state = Tclosed;
		convfree(c);
		c = find(in->dst, dport, in->src, sport);
	}
	if(c == nil)
		refuse(in, &s, sport, dport);
	else if(c->state == Cannounced){
		if((s.flags & (Fsyn|Fack|Frst)) == Fsyn)
			call(c, in, &s, sport, dport);
		else
			refuse(in, &s, sport, dport);
	}else{
		tcbinput(c->t, &s, ipnow());
		kick(c);
	}
	blockfree(b);
}

static void
unreach(Ipin *sent, uchar *p, int n, char *err, int hard, int mtu)
{
	Conv *c;
	u32 seq;

	USED(n);
	c = find(sent->src, nhgets(p), sent->dst, nhgets(p+2));
	if(c == nil || c->state != Cconnected)
		return;
	seq = nhgetl(p+4);
	if(seqlt(seq, c->t->suna) || seqgt(seq, c->t->smax))
		return;				/* of nothing that's out there: forged, or old (RFC 5927) */
	if(err != nil)
		tcbunreach(c->t, err, hard, ipnow());
	else if(mtu >= 68)
		tcbsetmss(c->t, mtu - Iphdrlen - Hdrlen, ipnow());
	kick(c);
}

u64
tcptimer(u64 now)
{
	u64 due, d;
	Conv *c;
	int i;

	due = 0;
	for(i = 0; i < tcpproto.nconv; i++){
		c = tcpproto.conv[i];
		if(c == nil || c->t == nil || c->state != Cconnected)
			continue;
		d = tcbdue(c->t);
		if(d != 0 && d <= now){
			tcbtimer(c->t, now);
			kick(c);
			if(tcpproto.conv[i] != c)
				continue;
			d = tcbdue(c->t);
		}
		if(d != 0 && (due == 0 || d < due))
			due = d;
	}
	return due;
}

static int
create(Conv *c)
{
	c->t = malloc(sizeof *c->t);
	if(c->t == nil)
		return -1;
	c->t->nagle = 1;
	c->t->aux = c;
	return 0;
}

static void
connect(Conv *c)
{
	u32 keep;
	int nagle;
	Tcb *t;

	t = c->t;
	nagle = t->nagle;
	keep = t->keep;
	tcbinit(t, isn(c->laddr, c->lport, c->raddr, c->rport), mssto(c->raddr));
	t->aux = c;
	t->nagle = nagle;
	t->keep = keep;
	stats.opens++;
	tcbconnect(t, ipnow());
	kick(c);
}

static void
announce(Conv *c)
{
	USED(c);
}

static int
connecting(Conv *c)
{
	return c->state == Cconnected && !connected(c);
}

/* nobody has it open any more */
static void
close(Conv *c)
{
	Conv *d;
	int i;

	if(c->state == Cannounced){
		/* nor will anybody take its calls */
		for(i = 0; i < tcpproto.nconv; i++){
			d = tcpproto.conv[i];
			if(d == nil || d->listener != c)
				continue;
			d->listener = nil;
			tcbabort(d->t, "connection reset", ipnow());
			kick(d);
		}
		return;
	}
	if(c->state == Cconnected){
		tcbclose(c->t, ipnow());
		if(c->t->state != Tclosed)
			kick(c);
	}
}

static int
done(Conv *c)
{
	return c->state != Cconnected || c->t->state == Tclosed;
}

static void
destroy(Conv *c)
{
	stats.retrans += c->t->nretrans;
	tcbfree(c->t);
	free(c->t);
	c->t = nil;
}

/*
 * The conversation longest in Time_wait goes before its time (the next of
 * the same ends is told apart by its numbers); with none there, the one
 * whose program left it longest ago with something still to send.
 */
static int
reclaim(void)
{
	Conv *c, *old, *orphan;
	int i;

	old = orphan = nil;
	for(i = 0; i < tcpproto.nconv; i++){
		c = tcpproto.conv[i];
		if(c == nil || c->inuse > 0 || c->state != Cconnected || !c->t->noreader)
			continue;
		if(c->t->state == Ttimewait){
			if(old == nil || c->t->waitdue < old->t->waitdue)
				old = c;
		}else if(orphan == nil || c->t->closedat < orphan->t->closedat)
			orphan = c;
	}
	if(old == nil)
		old = orphan;
	if(old == nil)
		return 0;
	tcbabort(old->t, nil, ipnow());
	old->t->state = Tclosed;	/* (it says nothing of one in Time_wait) */
	convfree(old);
	return 1;
}

void
tcpmtu(void)
{
	Conv *c;
	int i;

	for(i = 0; i < tcpproto.nconv; i++){
		c = tcpproto.conv[i];
		if(c == nil || c->state != Cconnected || c->t->state == Tclosed)
			continue;
		tcbsetmss(c->t, mssto(c->raddr), ipnow());
		kick(c);
	}
}

static void
noconn(Conv *c)
{
	if(c->state != Cconnected)
		error("not connected");
}

static long
tcpread(Conv *c, void *buf, long n)
{
	usize have, done, k;
	char *err;
	uchar *p;
	Tcb *t;

	t = c->t;
	noconn(c);
	if(n == 0)
		return 0;
	qlock(&c->rq);
	if(waserror()){
		up->psstate = nil;
		qunlock(&c->rq);
		nexterror();
	}
	up->psstate = "Tcp";
	while(!readable(c))
		sleep(&c->rr, readable, c);
	up->psstate = nil;
	/* only this reader takes from it, so what's there stays there */
	qlock(&iplock);
	have = tcbcanread(t);
	err = t->eof ? nil : t->err;
	qunlock(&iplock);
	if(have == 0){
		if(err != nil)
			error(err);
		poperror();
		qunlock(&c->rq);
		return 0;
	}
	if((usize)n > have)
		n = have;
	for(done = 0; done < (usize)n; done += k){
		k = n - done;
		p = tcbrpiece(t, done, &k);
		memmove((uchar*)buf + done, p, k);
	}
	qlock(&iplock);
	tcbrdone(t, n, ipnow());
	kick(c);
	qunlock(&iplock);
	poperror();
	qunlock(&c->rq);
	return n;
}

static long
tcpwrite(Conv *c, void *buf, long n)
{
	usize room, k, done;
	int closed;
	char *err;
	long sent;
	uchar *p;
	Tcb *t;

	t = c->t;
	noconn(c);
	qlock(&c->wq);
	if(waserror()){
		up->psstate = nil;
		qunlock(&c->wq);
		nexterror();
	}
	for(sent = 0; sent < n; sent += room){
		qlock(&iplock);
		room = t->state == Tclosed ? 0 : tcbcanwrite(t);
		closed = t->state == Tclosed || t->fin;
		err = t->err;
		qunlock(&iplock);
		if(room == 0){
			if(closed)
				error(err != nil ? err : Ehungup);
			up->psstate = "Tcp";
			sleep(&c->wr, writable, c);
			up->psstate = nil;
			continue;
		}
		if(room > (usize)(n - sent))
			room = n - sent;
		for(done = 0; done < room; done += k){
			k = room - done;
			p = tcbwpiece(t, done, &k);
			memmove(p, (uchar*)buf + sent + done, k);
		}
		qlock(&iplock);
		tcbwdone(t, room, ipnow());
		kick(c);
		qunlock(&iplock);
	}
	poperror();
	qunlock(&c->wq);
	return n;
}

static int
status(Conv *c, char *buf, int n)
{
	Tcb *t;

	t = c->t;
	if(c->state == Cidle)
		return snprint(buf, n, "Closed\n");
	if(c->state == Cannounced)
		return snprint(buf, n, "Listen\n");
	return snprint(buf, n, "%s qin %lu qout %lu in %llu out %llu again %llu ahead %llu twice %llu rtt %d rto %d cwnd %u window %u buffers %u %u%s%s\n",
		tcpstate[t->state], (usize)(t->rw - t->rr), (usize)(t->sw - t->sr), t->nin, t->nout, t->nretrans, t->nahead, t->ndup,
		t->srtt >> 3, t->rto, t->cwnd, t->swnd, t->rsize, t->ssize, t->err != nil ? ": " : "", t->err != nil ? t->err : "");
}

static int
ctl(Conv *c, int nf, char **f)
{
	Tcb *t;

	t = c->t;
	if(nf == 1 && strcmp(f[0], "hangup") == 0){
		if(c->state == Cconnected){
			tcbabort(t, "hangup", ipnow());
			kick(c);
		}
		return 0;
	}
	if(nf == 2 && strcmp(f[0], "nagle") == 0 && (strcmp(f[1], "on") == 0 || strcmp(f[1], "off") == 0)){
		t->nagle = strcmp(f[1], "on") == 0;
		return 0;
	}
	if(nf == 2 && strcmp(f[0], "keepalive") == 0){
		t->keep = strcmp(f[1], "off") == 0 ? 0 : parsenum(f[1], 1000, 24*3600*1000);
		if(c->state == Cconnected && t->state >= Testab){
			t->keepdue = t->keep != 0 ? ipnow() + t->keep : 0;
			ipwake(t->keepdue);
		}
		return 0;
	}
	return -1;
}

static int
ctlstate(Conv *c, char *buf, int n)
{
	int k;

	k = snprint(buf, n, "nagle %s\n", c->t->nagle ? "on" : "off");
	if(c->t->keep == 0)
		return k + snprint(buf+k, n-k, "keepalive off\n");
	return k + snprint(buf+k, n-k, "keepalive %u\n", c->t->keep);
}

static int
tcpstats(char *buf, int n)
{
	u64 again;
	int i;

	again = stats.retrans;
	for(i = 0; i < tcpproto.nconv; i++)
		if(tcpproto.conv[i] != nil)
			again += tcpproto.conv[i]->t->nretrans;
	return snprint(buf, n, "in %llu\nout %llu\nbad %llu\nsent again %llu\nopens %llu\ncalls %llu\nresets sent %llu\ncalls dropped %llu\n",
		stats.in, stats.out, stats.bad, again, stats.opens, stats.calls, stats.resets, stats.dropped);
}

Proto tcpproto = {
	.name = "tcp",
	.num = Pttcp,
	.help = "connect address!port [localport]\nannounce [address!]port\nnagle on|off\nkeepalive ms|off\nttl N\nhangup\n",
	.listens = 1,
	.create = create,
	.connect = connect,
	.announce = announce,
	.connecting = connecting,
	.close = close,
	.done = done,
	.destroy = destroy,
	.reclaim = reclaim,
	.read = tcpread,
	.write = tcpwrite,
	.status = status,
	.ctl = ctl,
	.ctlstate = ctlstate,
	.stats = tcpstats,
	.input = input,
	.unreach = unreach,
};
