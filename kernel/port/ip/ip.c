#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "net.h"
#include "ip.h"

/*
 * IPv4 (RFC 791): packets out, by the route to where they go, in fragments
 * if they're too long for it; packets in, put together again, to the
 * protocol they're for. A packet to ourselves is queued for the loopback's
 * process, so that nothing here is entered twice. Nothing is forwarded.
 */

enum {
	Dontfrag = 0x4000,
	Morefrags = 0x2000,
	Fragoff	= 0x1fff,	/* in eights of bytes */

	Nfrag	= 32,		/* packets being put together */
	Fragbytes = 256*1024,	/* of memory their pieces may hold, together */
	Fragms	= 30*1000,

	Loopmax	= 512,		/* packets to ourselves waiting, */
	Loopbytes = 1024*1024,	/* and the memory they may take, committed with their process */
};

typedef struct Frag Frag;
struct Frag {
	int	used;
	u32	src, dst;
	u16	id;
	u8	proto;
	u64	due;
	Block	*b;		/* the pieces, in order, each from its IP header */
	usize	bytes;
	int	total;		/* the data's length, once the last has come; or -1 */
};

static Frag frags[Nfrag];
static usize fragbytes;
static u16 ipid;

static struct {
	u64	in, out;
	u64	hdrerr, cksumerr, addrerr;
	u64	noproto;
	u64	noroute;
	u64	fragin, reassembled, fragdrop;
	u64	fragout;
} stats;

/* the loopback: packets to ourselves */
static struct {
	Lock	l;
	Bqueue	q;
	usize	bytes;		/* of memory, in q */
	Rendez	r;
} loop;

/* the timers: the process sleeps until due, or is told of one before it */
static struct {
	Rendez	r;
	u64	due;
	int	kick;
} timer;

u64
ipnow(void)
{
	return archns()/1000000 + 1;	/* never 0: a time that's 0 is none */
}

int
ipstats(char *buf, int n)
{
	return snprint(buf, n, "in %llu\nout %llu\nheader errors %llu\nchecksum errors %llu\nnot ours %llu\nno protocol %llu\n"
		"no route %llu\nfragments in %llu\nreassembled %llu\nfragments dropped %llu\nfragments out %llu\n",
		stats.in, stats.out, stats.hdrerr, stats.cksumerr, stats.addrerr, stats.noproto,
		stats.noroute, stats.fragin, stats.reassembled, stats.fragdrop, stats.fragout);
}

/* the IP packet in b to next, by f */
static void
ifcoput(Ipifc *f, u32 next, Block *b)
{
	f->out++;
	stats.out++;
	if(f->ether != nil){
		arpsend(f, next, b);
		return;
	}
	/* what's sent to the loopback and isn't ours is nobody's */
	blockfree(b);
}

static void
loopput(Block *b)
{
	usize n;

	stats.out++;
	n = blocksize(b);
	ilock(&loop.l);
	if(loop.bytes + n > Loopbytes){
		iunlock(&loop.l);
		blockfree(b);
		return;
	}
	loop.q.max = Loopmax;
	if(bqput(&loop.q, b) == 0)
		loop.bytes += n;
	iunlock(&loop.l);
	wakeup(&loop.r);
}

static void
iphdr(Block *b, int proto, u32 src, u32 dst, int ttl, int id, int frag)
{
	uchar *p;
	usize n;

	p = blockpush(b, Iphdrlen);
	n = BLEN(b);
	p[0] = 0x45;
	p[1] = 0;
	hnputs(p+2, n);
	hnputs(p+4, id);
	hnputs(p+6, frag);
	p[8] = ttl;
	p[9] = proto;
	hnputs(p+10, 0);
	hnputl(p+12, src);
	hnputl(p+16, dst);
	hnputs(p+10, ipcksum(p, Iphdrlen, 0));
}

static int
fragment(Ipifc *f, u32 next, Block *b, int proto, u32 src, u32 dst, int ttl, int id)
{
	usize off, n, max;
	Block *nb;

	max = (f->mtu - Iphdrlen) & ~7;
	for(off = 0; off < BLEN(b); off += n){
		n = BLEN(b) - off;
		if(n > max)
			n = max;
		if((nb = blockalloc(n)) == nil)
			break;		/* as good as lost on the way */
		memmove(nb->wp, b->rp + off, n);
		nb->wp += n;
		iphdr(nb, proto, src, dst, ttl, id, off>>3 | (off + n < BLEN(b) ? Morefrags : 0));
		stats.fragout++;
		ifcoput(f, next, nb);
	}
	blockfree(b);
	return 0;
}

int
ipoput(Block *b, int proto, u32 src, u32 dst, int ttl, int df)
{
	Ipifc *f;
	u32 next;

	if(BLEN(b) + Iphdrlen > Ipmax){
		blockfree(b);
		return -1;
	}
	if(ipself(dst)){
		iphdr(b, proto, src, dst, ttl, ipid++, 0);
		loopput(b);
		return 0;
	}
	if((f = iproute(dst, &next)) == nil){
		stats.noroute++;
		blockfree(b);
		return -1;
	}
	if(BLEN(b) + Iphdrlen > (usize)f->mtu){
		if(df){
			blockfree(b);
			return -1;
		}
		return fragment(f, next, b, proto, src, dst, ttl, ipid++);
	}
	iphdr(b, proto, src, dst, ttl, ipid++, df ? Dontfrag : 0);
	ifcoput(f, next, b);
	return 0;
}

static int
hdrlen(Block *b)
{
	return (b->rp[0] & 0xf) * 4;
}

/* a piece's place in its packet, and its length */
static int
fragat(Block *b, int *n)
{
	*n = (int)BLEN(b) - hdrlen(b);
	return (nhgets(b->rp+6) & Fragoff) << 3;
}

static void
fragfree(Frag *f)
{
	Block *b;

	while((b = f->b) != nil){
		f->b = b->next;
		blockfree(b);
	}
	fragbytes -= f->bytes;
	memset(f, 0, sizeof *f);
}

/* the oldest give way to what's new */
static void
fragroom(usize n)
{
	Frag *f, *old;

	while(fragbytes + n > Fragbytes){
		old = nil;
		for(f = frags; f < frags + Nfrag; f++)
			if(f->used && (old == nil || f->due < old->due))
				old = f;
		if(old == nil)
			return;
		stats.fragdrop++;
		fragfree(old);
	}
}

static Frag*
fragfind(Block *b)
{
	Frag *f, *new;
	uchar *p;

	p = b->rp;
	new = nil;
	for(f = frags; f < frags + Nfrag; f++){
		if(!f->used){
			if(new == nil)
				new = f;
		}else if(f->id == nhgets(p+4) && f->proto == p[9] && f->src == nhgetl(p+12) && f->dst == nhgetl(p+16))
			return f;
	}
	if(new == nil){
		for(f = new = frags; f < frags + Nfrag; f++)
			if(f->due < new->due)
				new = f;
		stats.fragdrop++;
		fragfree(new);
	}
	new->used = 1;
	new->id = nhgets(p+4);
	new->proto = p[9];
	new->src = nhgetl(p+12);
	new->dst = nhgetl(p+16);
	new->total = -1;
	new->due = ipnow() + Fragms;
	ipwake(new->due);
	return new;
}

/*
 * b is a piece of a packet: the whole of it, once every piece has come, or
 * nil. Pieces that overlap are nobody's honest work: the packet's dropped.
 */
static Block*
reassemble(Block *b)
{
	Block **l, *q, *nb;
	int at, n, qat, qn, off, hl;
	Frag *f;

	stats.fragin++;
	at = fragat(b, &n);
	if(n <= 0 || at + n > Ipmax - Iphdrlen || ((nhgets(b->rp+6) & Morefrags) && n % 8 != 0)){
		blockfree(b);
		return nil;
	}
	fragroom(blocksize(b));
	f = fragfind(b);
	for(l = &f->b; (q = *l) != nil; l = &q->next){
		qat = fragat(q, &qn);
		if(at == qat && n == qn){
			blockfree(b);		/* it again */
			return nil;
		}
		if(at < qat + qn && qat < at + n)
			goto drop;
		if(qat > at)
			break;
	}
	if((nhgets(b->rp+6) & Morefrags) == 0){
		if(f->total >= 0)
			goto drop;
		f->total = at + n;
	}
	b->next = *l;
	*l = b;
	f->bytes += blocksize(b);
	fragbytes += blocksize(b);
	if(f->total < 0)
		return nil;
	off = 0;
	for(q = f->b; q != nil; q = q->next){
		qat = fragat(q, &qn);
		if(qat != off || (qat + qn > f->total))
			break;
		off += qn;
	}
	if(q != nil && off < f->total){
		qat = fragat(q, &qn);
		if(qat + qn > f->total)
			goto drop2;
		return nil;
	}
	if(q != nil)
		goto drop2;
	if(off != f->total)
		return nil;
	hl = hdrlen(f->b);
	nb = blockalloc(hl + f->total);
	if(nb == nil)
		goto drop2;
	memmove(nb->wp, f->b->rp, hl);
	nb->wp += hl;
	for(q = f->b; q != nil; q = q->next){
		fragat(q, &qn);
		memmove(nb->wp, q->rp + hdrlen(q), qn);
		nb->wp += qn;
	}
	hnputs(nb->rp+2, BLEN(nb));
	hnputs(nb->rp+6, 0);
	fragfree(f);
	stats.reassembled++;
	return nb;
drop:
	blockfree(b);
drop2:
	stats.fragdrop++;
	fragfree(f);
	return nil;
}

u64
fragtimer(u64 now)
{
	Frag *f;
	u64 due;

	due = 0;
	for(f = frags; f < frags + Nfrag; f++){
		if(!f->used)
			continue;
		if(f->due <= now){
			stats.fragdrop++;
			fragfree(f);
		}else if(due == 0 || f->due < due)
			due = f->due;
	}
	return due;
}

void
ipin(Ipifc *f, Block *b)
{
	Proto **pp, *pr;
	uchar *p;
	Ipin in;
	int hl, len;

	stats.in++;
	f->in++;
	p = b->rp;
	if(BLEN(b) < Iphdrlen || p[0]>>4 != 4 || (hl = hdrlen(b)) < Iphdrlen || (usize)hl > BLEN(b) ||
	   (len = nhgets(p+2)) < hl || (usize)len > BLEN(b)){
		stats.hdrerr++;
		goto bad;
	}
	if(ipcksum(p, hl, 0) != 0){
		stats.cksumerr++;
		goto bad;
	}
	b->wp = b->rp + len;		/* what an Ethernet padded it with isn't it */
	in.ifc = f;
	in.src = nhgetl(p+12);
	in.dst = nhgetl(p+16);
	in.ttl = p[8];
	in.bcast = in.dst == Ipbcast || ipselfbcast(in.dst);
	/* nobody is at such an address, to be answered (RFC 1122, 3.2.1.3); and what's from ourselves doesn't come by an Ethernet */
	if(in.src == 0 || IPMULTI(in.src) || ipselfbcast(in.src) ||
	   (f->ether != nil && (ipself(in.src) || IPLOOP(in.dst))))
		goto notours;
	if(!in.bcast && !ipself(in.dst))
		goto notours;
	if(nhgets(p+6) & (Morefrags|Fragoff)){
		if((b = reassemble(b)) == nil)
			return;
		p = b->rp;
		hl = hdrlen(b);
	}
	in.hdr = p;
	for(pp = protos; (pr = *pp) != nil; pp++)
		if(pr->num == p[9] && pr->input != nil){
			b->rp += hl;
			pr->input(&in, b);
			return;
		}
	stats.noproto++;
	b->rp += hl;
	icmpunreach(&in, b, 3, 2);
	blockfree(b);
	return;
notours:
	stats.addrerr++;
	blockfree(b);
	return;
bad:
	f->inerr++;
	blockfree(b);
}

void
ipetherin(void *v, Block *b)
{
	Ipifc *f;

	b->rp += Etherhdr;
	qlock(&iplock);
	f = etherifc(v);
	if(f != nil)
		ipin(f, b);
	else
		blockfree(b);
	qunlock(&iplock);
}

static int
haveloop(void *v)
{
	USED(v);
	return loop.q.head != nil;
}

static void
loopproc(void *v)
{
	Block *b;

	USED(v);
	bigunlock();
	for(;;){
		ilock(&loop.l);
		b = bqget(&loop.q);
		if(b != nil)
			loop.bytes -= blocksize(b);
		iunlock(&loop.l);
		if(b == nil){
			tsleepkeep(&loop.r, haveloop, nil, 10*1000);
			continue;
		}
		qlock(&iplock);
		if(ipifcproto.conv[0] != nil)
			ipin(ipifcproto.conv[0]->ifc, b);
		else
			blockfree(b);
		qunlock(&iplock);
	}
}

void
ipwake(u64 due)
{
	if(due == 0 || (timer.due != 0 && timer.due <= due))
		return;
	timer.due = due;
	timer.kick = 1;
	wakeup(&timer.r);
}

static int
kicked(void *v)
{
	USED(v);
	return timer.kick;
}

static u64
sooner(u64 a, u64 b)
{
	return a == 0 || (b != 0 && b < a) ? b : a;
}

static void
timerproc(void *v)
{
	u64 now, due;

	USED(v);
	bigunlock();
	for(;;){
		qlock(&iplock);
		timer.kick = 0;
		timer.due = 0;
		now = ipnow();
		due = sooner(sooner(arptimer(now), fragtimer(now)), tcptimer(now));
		ipwake(due);
		timer.kick = 0;
		due = timer.due;
		qunlock(&iplock);
		now = ipnow();
		if(due == 0)
			tsleepkeep(&timer.r, kicked, nil, 60*1000);
		else if(due > now)
			tsleepkeep(&timer.r, kicked, nil, due - now);
	}
}

/*
 * The stack's own processes, made when something first opens a
 * conversation: a machine that doesn't use the network hasn't got them.
 */
void
ipkprocs(void)
{
	static int loops, times;

	if(!loops){
		if(commit(Loopbytes >> PGSHIFT) < 0)
			error(Enomem);
		if(kproc("kiploop", loopproc, nil) == nil){
			uncommit(Loopbytes >> PGSHIFT);
			error(Enomem);
		}
		loops = 1;
	}
	if(!times && kproc("kiptimer", timerproc, nil) == nil)
		error(Enomem);
	times = 1;
}
