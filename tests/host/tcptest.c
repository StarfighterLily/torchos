/*
 * tcptest: TCP's engine (kernel/port/ip/tcb.c) on the host (docs/build.md,
 * "Host unit tests"), built with ASan and UBSan.
 *
 *	tcptest seed rounds [-v]	what each round did
 *	tcptest seed -round		that one alone, every segment of it
 *
 * Two ends and a wire between them, in time that's only counted: segments
 * are lost, repeated, delayed past one another and held to a rate; the
 * programs at the ends write and read as they please, or not at all for
 * minutes. What each reads must be what the other wrote, each end must
 * close, and nothing may stand still. After every event what the engine
 * keeps is checked to make sense, and every segment to be within the
 * window it was given. Some rounds forge segments: ones that must do no
 * harm, and in others anything at all, which mustn't break the engine.
 * Exits 1 at the first difference, having said which round.
 */
#include "tcpsys.h"
#include "tcb.h"

enum {
	Maxwire	= 4096,
	Maxseg	= 2048,
};

typedef struct Wire Wire;
struct Wire {
	u64	when;
	u64	order;
	int	to;
	Tcpseg	s;
	uchar	*data;
};

typedef struct End End;
struct End {
	Tcb	t;
	int	live;		/* t has begun */
	u64	total;		/* to write */
	u64	expect;		/* to read */
	u64	wrote, nread;
	u64	salt;		/* what it writes */
	u64	nextapp;
	int	closed;
	int	sloweach;	/* it reads this rarely, ms */
	int	reads;		/* at most this much */
	u64	busy;		/* the wire from it is sending until then */
	u32	top;		/* past the last it's sent */
	int	began;
	int	fast;		/* it writes and reads all it can */
	int	stuck;		/* it never reads */
	int	quit;		/* in 1000: it closes when it likes */
	u32	edge;		/* of the window, as it last told it */
	int	told;
	int	wasrec;
	u64	twsince;
};

/* a round's wire */
static struct {
	int	loss, dup, reorder;	/* in 1000 */
	int	delay, jitter;		/* ms */
	int	rate;			/* bytes a ms; 0, any */
	int	queue;			/* ms of it */
	int	nots, nowscale;		/* the SYNs say less */
	int	mss[2];
	int	forge;			/* 1, what must do no harm; 2, anything */
	u64	dead;			/* from here on nothing arrives */
	int	lossless;
	int	early;			/* an end may close, or not read, and not all need come */
	int	nomem;			/* in 1000 */
} W;

static Wire wire[Maxwire];
static int nwire;
static u64 nsent;
static End E[2];
static u64 now;
static u64 rnd;
static int verbose;
static u64 theseed;
static int theround;

static u64
next(void)
{
	rnd ^= rnd << 13;
	rnd ^= rnd >> 7;
	rnd ^= rnd << 17;
	return rnd;
}

static u32
below(u32 n)
{
	return n == 0 ? 0 : (u32)(next() >> 11) % n;
}

static void
bad(char *why)
{
	printf("tcptest: seed %llu round %d, at %llu ms: %s\n", theseed, theround, now, why);
	for(int i = 0; i < 2; i++)
		printf("  end %d: %s err %s wrote %llu of %llu read %llu of %llu una %u nxt %u max %u rnxt %u swnd %u cwnd %u rto %d nrexmt %d\n",
			i, tcpstate[E[i].t.state], E[i].t.err ? E[i].t.err : "-", E[i].wrote, E[i].total, E[i].nread, E[i].expect,
			E[i].t.suna - E[i].t.iss, E[i].t.snxt - E[i].t.iss, E[i].t.smax - E[i].t.iss, E[i].t.rnxt - E[i].t.irs,
			E[i].t.swnd, E[i].t.cwnd, E[i].t.rto, E[i].t.nrexmt);
	exit(1);
}

static uchar
byteat(u64 salt, u64 i)
{
	u64 x;

	x = (i ^ salt) * 0x9e3779b97f4a7c15ULL;
	return x >> 56;
}

void*
tcpbufalloc(u32 n)
{
	if(W.nomem && below(1000) < (u32)W.nomem)
		return nil;
	return malloc(n);
}

void
tcpbuffree(void *p, u32 n)
{
	USED(n);
	free(p);
}

static void
put(int to, Tcpseg *s, uchar *data, u64 when)
{
	Wire *w;

	if(nwire == Maxwire)
		return;			/* lost */
	w = &wire[nwire++];
	w->when = when;
	w->order = nsent++;
	w->to = to;
	w->s = *s;
	w->data = malloc(s->len ? s->len : 1);
	if(s->len > 0)
		memmove(w->data, data, s->len);
}

/* what an end of the test's own making would say */
static void
check(int i)
{
	Tcb *t;

	t = &E[i].t;
	if(t->state == Ttimewait && E[i].twsince == 0)
		E[i].twsince = now;
	if(t->state == Tclosed && E[i].twsince != 0){
		if(now - E[i].twsince < 60000)
			bad("Time_wait cut short");
		E[i].twsince = 0;
	}
	if(t->sw - t->sr > t->ssize)
		bad("more written than the buffer holds");
	if(t->rw - t->rr > t->rsize)
		bad("more received than the buffer holds");
	if(t->state == Tclosed)
		return;
	if(seqgt(t->suna, t->snxt) || seqgt(t->snxt, t->smax))
		bad("suna, snxt and smax out of order");
	if(t->state >= Testab && t->cwnd < (u32)t->smss)
		bad("cwnd less than a segment");
	if(t->state >= Testab && t->rnxt != t->irs + 1 + (u32)t->rw + (t->eof ? 1 : 0))
		bad("rnxt isn't what's been received");
	for(int k = 0; k < t->nooo; k++){
		if(t->ooo[k].s >= t->ooo[k].e || t->ooo[k].s <= t->rw || t->ooo[k].e > t->rr + t->rsize)
			bad("a piece ahead that can't be");
		if(k > 0 && t->ooo[k-1].e >= t->ooo[k].s)
			bad("pieces ahead that touch");
	}
	/* a loss halves what may be out */
	if(t->recovering && !E[i].wasrec && t->cwnd > (t->smax - t->suna)/2 + 6*t->smss)
		bad("a loss that didn't slow it");
	E[i].wasrec = t->recovering;
	if(t->state != Ttimewait && t->state != Tfinwait2 && t->smax != t->suna && t->rexmtdue == 0 && t->persistdue == 0)
		bad("something's out and there's no timer for it");
	if(t->state == Tfinwait2 && t->waitdue == 0)
		bad("Finwait2 with no end");
}

void
tcpsend(Tcb *t, Tcpseg *s)
{
	static uchar data[Maxseg];
	Tcpseg out;
	End *e, *o;
	u64 when, start;
	u32 room;
	int me;

	me = t == &E[1].t;
	e = &E[me];
	o = &E[!me];
	if(s->len > Maxseg || (int)s->len > t->mss || (o->live && (int)s->len > W.mss[!me]))
		bad("a segment larger than it may be");
	if(s->len > 0)
		tcbcopy(t, s, data);
	if(verbose > 1)
		printf("%llu: %d sends seq %u len %u flags %x ack %u wnd %u: persist %llu rexmt %llu cwnd %u rto %d dup %d rec %d\n", now, me, s->seq - t->iss,
			s->len, s->flags, s->ack - t->irs, s->wnd, t->persistdue, t->rexmtdue, t->cwnd, t->rto, t->dupacks, t->recovering);
	for(u32 k = 0; k < s->len; k++)
		if(data[k] != byteat(e->salt, s->off + k))
			bad("a segment of what wasn't written there");
	/* within the window it was given, but for a probe's byte; a FIN may be past it (radv itself is rounded down) */
	if(o->live && o->t.state >= Testab && s->len > 1 && (s->flags & Frst) == 0 && W.forge < 2 &&
	   t->persistdue == 0 && seqgt(s->seq + s->len, o->t.irs + 1 + (u32)(o->t.rr + o->t.rsize)))
		bad("sent past the window");
	/* what it says may be sent, it doesn't take back, but for the rounding */
	if((s->flags & (Fack|Frst|Fsyn)) == Fack){
		u32 edge = s->ack + ((u32)s->wnd << t->rscale);
		if(e->told && seqlt(edge + (1<<Tcpscale), e->edge))
			bad("a window taken back");
		if(!e->told || seqgt(edge, e->edge))
			e->edge = edge;
		e->told = 1;
	}
	/* an acknowledgement is numbered past what's been sent, or it may be taken for an old segment */
	if(s->len == 0 && s->flags == Fack && W.forge < 2 && s->seq != t->smax && s->seq != t->suna + t->swnd && s->seq != t->suna - 1)
		bad("an acknowledgement with an old number");
	if(t->nagle && s->len > 0 && (int)s->len < t->smss && !(s->flags & Ffin) && s->seq != t->suna &&
	   (!e->began || seqge(s->seq, e->top)) && s->len < t->smaxwnd/2 && t->persistdue == 0)
		bad("a small segment with something outstanding");
	if(W.lossless && e->began && seqlt(s->seq + 1, e->top) && s->len > 1)	/* (a probe of the window sends a byte early) */
		bad("sent again, though nothing's lost");
	if(!e->began || seqgt(s->seq + s->len, e->top))
		e->top = s->seq + s->len;
	e->began = 1;
	out = *s;
	out.data = nil;
	if(out.flags & Fsyn){
		if(W.nots)
			out.ts = 0;
		if(W.nowscale)
			out.wscale = -1;
	}
	if(W.dead != 0 && now >= W.dead)
		return;
	start = now;
	if(W.rate != 0){
		if(e->busy > now)
			start = e->busy;
		room = start - now;
		if(room > (u32)W.queue)
			return;			/* the queue's full */
		e->busy = start + (s->len + 60) / W.rate;
		start = e->busy;
	}
	for(int n = below(1000) < (u32)W.dup ? 2 : 1; n > 0; n--){
		if(below(1000) < (u32)W.loss)
			continue;
		when = start + W.delay;
		if(below(1000) < (u32)W.reorder)
			when += below(W.jitter + 1);
		put(!me, &out, data, when);
	}
}

/* what the kernel answers a segment for no connection with */
static void
refuse(int to, Tcpseg *in)
{
	Tcpseg s;

	if(in->flags & Frst)
		return;
	memset(&s, 0, sizeof s);
	s.wscale = -1;
	s.flags = Frst;
	if(in->flags & Fack)
		s.seq = in->ack;
	else{
		s.flags |= Fack;
		s.ack = in->seq + in->len + ((in->flags & Fsyn) != 0) + ((in->flags & Ffin) != 0);
	}
	put(to, &s, nil, now + W.delay);
}

static void
deliver(Wire *w)
{
	Tcpseg s;
	End *e;
	int late;

	e = &E[w->to];
	s = w->s;
	s.data = w->data;
	late = e->live && e->t.noreader && (e->t.state == Tfinwait1 || e->t.state == Tfinwait2) && s.len > 0 &&
		s.seq == e->t.rnxt && !e->t.ts && s.flags & Fack && !(s.flags & (Frst|Fsyn)) && W.forge == 0 && s.ack == e->t.suna;
	if(!e->live){
		if((s.flags & (Fsyn|Fack|Frst)) == Fsyn){
			tcbinit(&e->t, (u32)next(), W.mss[w->to]);
			e->live = 1;
			tcbaccept(&e->t, &s, now);
			e->nextapp = now;
		}else if((s.flags & Frst) == 0)
			refuse(!w->to, &s);
	}else if(e->t.state == Tclosed)
		refuse(!w->to, &s);
	else
		tcbinput(&e->t, &s, now);
	if(late && e->t.state != Tclosed)
		bad("data for a program that's gone, taken");
	check(w->to);
	if(verbose > 1)
		printf("%llu: %d is given seq %u len %u flags %x ack %u wnd %u: una %u rnxt %u swnd %u\n", now, w->to, w->s.seq - e->t.irs, w->s.len,
			w->s.flags, w->s.ack - e->t.iss, w->s.wnd, e->t.suna - e->t.iss, e->t.rnxt - e->t.irs, e->t.swnd);
}

/* a program's turn: 1 if it has any more to do */
static void
app(int i)
{
	uchar *p;
	End *e;
	Tcb *t;
	usize n, k, done;

	e = &E[i];
	t = &e->t;
	e->nextapp = now + (e->fast ? 1 : 1 + below(below(20) == 0 ? 300 : 5));
	if(e->closed)
		return;
	if(t->state >= Testab || t->state == Tclosed){
		/* read */
		if(tcbcanread(t) > 0 && !e->stuck){
			n = e->fast ? e->reads : 1 + below(e->reads);
			if(n > tcbcanread(t))
				n = tcbcanread(t);
			for(done = 0; done < n; done += k){
				k = n - done;
				p = tcbrpiece(t, done, &k);
				if(W.forge < 2)
					for(usize j = 0; j < k; j++)
						if(p[j] != byteat(E[!i].salt, e->nread + done + j))
							bad("read what wasn't written");
			}
			tcbrdone(t, n, now);
			e->nread += n;
			if(t->state >= Testab && t->state != Ttimewait && !t->eof && t->rbuf != nil &&
			   t->rsize - (u32)(t->rw - t->rr) >= (seqlt(t->radv, t->rnxt) ? 0 : t->radv - t->rnxt) + 2*t->mss + (1<<Tcpscale) && t->rsize >= 4u*t->mss)
				bad("room, and it isn't said");
			if(e->sloweach)
				e->nextapp = now + below(e->sloweach);
		}
		/* write */
		n = tcbcanwrite(t);
		if(t->state != Tclosed && e->wrote < e->total && n > 0){
			k = e->fast ? n : 1 + below(below(4) == 0 ? 100000 : 3000);
			if(n > k)
				n = k;
			if(n > e->total - e->wrote)
				n = e->total - e->wrote;
			for(done = 0; done < n; done += k){
				k = n - done;
				p = tcbwpiece(t, done, &k);
				for(usize j = 0; j < k; j++)
					p[j] = byteat(e->salt, e->wrote + done + j);
			}
			/* before: what's sent is checked against it */
			e->wrote += n;
			tcbwdone(t, n, now);
		}
	}
	check(i);
	if(e->quit && t->state >= Testab && below(1000) < (u32)e->quit){
		n = tcbcanread(t);
		e->closed = 1;
		tcbclose(t, now);
		if(n > 0 && t->state != Tclosed)
			bad("closed with something unread, and the other end isn't told");
		check(i);
		return;
	}
	if(e->stuck && t->state != Tclosed)
		return;
	if(t->state == Tclosed && (tcbcanread(t) == 0 || e->stuck)){
		e->closed = 1;
		return;
	}
	if((e->wrote == e->total && e->nread >= e->expect) || (t->eof && tcbcanread(t) == 0)){
		if(W.forge < 2 && !W.early && t->eof && e->nread < e->expect)
			bad("the end came before all that was written");
		e->closed = 1;
		tcbclose(t, now);
		check(i);
	}
}

/* something that mustn't do harm, or (2) anything at all, as if from the other end */
static void
forge(int to)
{
	static uchar junk[Maxseg];
	Tcpseg s;
	uchar *data;
	Tcb *t;

	t = &E[to].t;
	if(!E[to].live || t->state < Testab)
		return;
	memset(&s, 0, sizeof s);
	s.wscale = -1;
	s.ack = t->suna;
	s.wnd = next();
	if(W.forge == 1){
		switch(below(6)){
		case 0:		/* a reset that's only near */
			s.flags = Frst;
			s.seq = t->rnxt + 1 + below(60000);
			break;
		case 1:		/* a SYN in the window */
			s.flags = Fsyn;
			s.seq = t->rnxt + below(60000);
			break;
		case 2:		/* an acknowledgement of what was never sent */
			s.flags = Fack;
			s.seq = t->rnxt;
			s.ack = t->smax + 1 + below(1<<30);
			break;
		case 3:		/* data from outside the window, before and after */
			s.flags = Fack;
			s.seq = below(2) ? t->rnxt + 2*Tcpbufmax + below(1<<29) : t->rnxt - 100000 - below(1<<29);
			s.len = 1 + below(1000);
			break;
		case 4:		/* a very old acknowledgement */
			s.flags = Fack;
			s.seq = t->rnxt;
			s.ack = t->suna - 2*Tcpbufmax - below(1<<29);
			break;
		case 5:		/* an old timestamp */
			if(!t->ts || now < 100000)
				return;
			s.flags = Fack;
			s.seq = t->rnxt;
			s.len = 100;
			s.ts = 1;
			s.tsval = t->tsrecent - 1 - below(1<<20);
			break;
		}
	}else{
		s.flags = below(64);
		s.seq = t->rnxt + (below(4) == 0 ? (u32)next() : below(140000) - 70000);
		s.ack = (below(2) ? t->suna : t->smax) + (below(4) == 0 ? (u32)next() : below(3000) - 1500);
		s.len = below(3) ? below(1400) : 0;
		s.mss = below(3) ? 0 : below(65536);
		s.wscale = below(3) ? -1 : (int)below(20);
		s.ts = below(2);
		s.tsval = t->tsrecent + below(100);
		s.tsecr = below(3) ? (u32)now : (u32)next();
	}
	s.data = data = malloc(s.len ? s.len : 1);	/* its own, so that the sanitizer sees past its end */
	memmove(s.data, junk, s.len);
	tcbinput(t, &s, now);
	free(data);
	check(to);
}

static void
round1(void)
{
	u64 t, due, end;
	int i, k, best;

	memset(E, 0, sizeof E);
	memset(&W, 0, sizeof W);
	nwire = 0;
	/* sometimes near where 32 bits of milliseconds go round */
	now = below(3) == 0 ? 0xffffffffULL - below(20000) : 1 + below(1000000);
	for(i = 0; i < 2; i++){
		E[i].total = below(4) == 0 ? below(3) : below(below(2) ? 4000 : 600000);
		E[i].salt = next();
		E[i].reads = below(3) == 0 ? 50 + below(100) : 65536;
		E[i].sloweach = below(4) == 0 ? below(2000) : 0;
		W.mss[i] = below(4) == 0 ? 200 + below(1200) : 1460;
	}
	W.nots = below(4) == 0;
	W.nowscale = below(4) == 0;
	W.delay = below(3) == 0 ? below(400) : below(20);
	W.jitter = below(100);
	switch(below(8)){
	case 0:
		W.lossless = 1;
		break;
	case 1:
		W.rate = 100 + below(2000);
		W.queue = 10 + below(200);
		break;
	case 2:
		W.forge = 1;
		W.loss = below(20);
		W.dup = below(20);
		W.reorder = below(20);
		break;
	case 3:
		W.forge = 2;
		W.loss = below(20);
		break;
	case 4:
		W.loss = below(150);
		W.dup = below(200);
		W.reorder = below(400);
		break;
	case 5:
		W.loss = W.dup = W.reorder = 10;
		break;
	case 6:
		/* an end that stops reading: the other's close mustn't wait on it for ever */
		W.early = 1;
		E[1].stuck = 1;
		E[0].total = 200000 + below(400000);
		E[0].quit = 1 + below(20);
		W.loss = below(20);
		break;
	case 7:
		W.early = 1;
		E[0].quit = below(30);
		E[1].quit = below(30);
		W.loss = below(20);
		W.reorder = below(100);
		break;
	}
	if(E[1].stuck)
		E[1].quit = 0;
	if(below(12) == 0 && !W.lossless)
		W.dead = now + below(10000);
	if(below(20) == 0)
		W.nomem = 300;
	E[0].expect = E[1].total;
	E[1].expect = E[0].total;
	tcbinit(&E[0].t, below(3) == 0 ? 0xffffff00U + below(256) : (u32)next(), W.mss[0]);
	E[0].t.nagle = below(2);
	E[0].t.keep = below(4) == 0 ? 1000 + below(5000) : 0;
	E[0].live = 1;
	/* an end has to know what the other is doing for its first segment's sake */
	tcbconnect(&E[0].t, now);
	if(below(10) == 0){
		/* both at once */
		tcbinit(&E[1].t, (u32)next(), W.mss[1]);
		E[1].live = 1;
		tcbconnect(&E[1].t, now);
		E[1].nextapp = now;
	}
	E[0].nextapp = now;
	end = now + 6ULL*3600*1000;
	for(;;){
		/* what's next: the wire, a timer, a program */
		best = -1;
		for(k = 0; k < nwire; k++)
			if(best < 0 || wire[k].when < wire[best].when ||
			   (wire[k].when == wire[best].when && wire[k].order < wire[best].order))
				best = k;
		t = best >= 0 ? wire[best].when : 0;
		for(i = 0; i < 2; i++)
			if(E[i].live){
				due = tcbdue(&E[i].t);
				if(due != 0 && (t == 0 || due < t))
					t = due;
				if(!E[i].closed && (t == 0 || E[i].nextapp < t))
					t = E[i].nextapp;
			}
		if(t == 0)
			break;
		if(t > now)
			now = t;
		if(now > end){
			/* an end that only reads isn't told that the other has gone, without keepalives */
			if(W.forge == 2 || ((W.dead || W.nomem || W.early) && (E[0].t.state == Tclosed || E[1].t.state == Tclosed)))
				break;
			bad("it goes on for ever");
		}
		if(best >= 0 && wire[best].when <= now){
			Wire w = wire[best];
			wire[best] = wire[--nwire];
			deliver(&w);
			free(w.data);
			if(W.forge && below(3) == 0)
				forge(below(2));
			continue;
		}
		for(i = 0; i < 2; i++)
			if(E[i].live){
				due = tcbdue(&E[i].t);
				if(due != 0 && due <= now){
					tcbtimer(&E[i].t, now);
					if(tcbdue(&E[i].t) == due)
						bad("a timer that doesn't go off");
					check(i);
				}
				if(!E[i].closed && E[i].nextapp <= now)
					app(i);
			}
	}
	for(i = 0; i < 2; i++){
		if(!E[i].live || now > end)
			continue;
		if(E[i].t.state != Tclosed)
			bad("an end that never closed");
		if(!E[i].closed && !E[i].stuck)
			bad("a program that never finished");
		/* it was given up on, so it was tried for a while: each wait twice the one before */
		if(W.dead && E[i].t.err != nil && strcmp(E[i].t.err, "connection timed out") == 0 && E[i].t.nrexmt > 12 && now - W.dead < 60000)
			bad("given up on too soon");
		if(W.forge < 2 && !W.early && !W.dead && !W.nomem && (E[i].nread != E[i].expect || E[i].wrote != E[i].total))
			bad("not everything came");
		if(W.lossless && !W.nomem && E[0].total + E[0].expect > 0 && !E[0].sloweach && !E[1].sloweach && E[i].t.err != nil)	/* (Finwait2 waits only so long for a slow reader) */
			bad("an error with nothing wrong");
	}
	if(W.dead && !W.early && W.forge < 2 && now <= end && E[0].t.err == nil && E[0].nread < E[0].expect)
		bad("the other end went, and nobody was told");
	if(verbose)
		printf("round %d: %llu ms, %llu+%llu bytes, %llu+%llu segments, %llu+%llu again, %s/%s\n", theround, now - (end - 6ULL*3600*1000),
			E[0].wrote, E[1].wrote, E[0].t.nout, E[1].t.nout, E[0].t.nretrans, E[1].t.nretrans,
			E[0].t.err ? E[0].t.err : "-", E[1].t.err ? E[1].t.err : "-");
	for(i = 0; i < 2; i++)
		if(E[i].live)
			tcbfree(&E[i].t);
	for(k = 0; k < nwire; k++)
		free(wire[k].data);
}

/* one way, 8 MB, a path of rtt ms with 1% lost (or none): how many ms it took */
static u64
speed(int rtt, int loss, int rate, u64 max, char *what)
{
	u64 t, due, start;
	int i, k, best;

	memset(E, 0, sizeof E);
	memset(&W, 0, sizeof W);
	nwire = 0;
	now = start = 5000;
	W.delay = rtt/2;
	W.loss = loss;
	W.rate = rate;
	W.queue = 100;
	W.mss[0] = W.mss[1] = 1460;
	E[0].total = E[1].expect = 8*1024*1024;
	E[0].reads = E[1].reads = 1<<20;
	E[0].fast = E[1].fast = 1;
	tcbinit(&E[0].t, 1, 1460);
	E[0].live = 1;
	tcbconnect(&E[0].t, now);
	E[0].nextapp = now;
	for(;;){
		best = -1;
		for(k = 0; k < nwire; k++)
			if(best < 0 || wire[k].when < wire[best].when ||
			   (wire[k].when == wire[best].when && wire[k].order < wire[best].order))
				best = k;
		t = best >= 0 ? wire[best].when : 0;
		for(i = 0; i < 2; i++)
			if(E[i].live){
				due = tcbdue(&E[i].t);
				if(due != 0 && (t == 0 || due < t))
					t = due;
				if(!E[i].closed && (t == 0 || E[i].nextapp < t))
					t = E[i].nextapp;
			}
		if(t == 0 || E[1].nread == E[1].expect)
			break;
		if(t > now)
			now = t;
		if(best >= 0 && wire[best].when <= now){
			Wire w = wire[best];
			wire[best] = wire[--nwire];
			deliver(&w);
			free(w.data);
			continue;
		}
		for(i = 0; i < 2; i++)
			if(E[i].live){
				due = tcbdue(&E[i].t);
				if(due != 0 && due <= now)
					tcbtimer(&E[i].t, now);
				if(!E[i].closed && E[i].nextapp <= now)
					app(i);
			}
	}
	if(verbose)
		printf("%s: %llu ms, buffers %u and %u, %llu sent again of %llu\n", what, now - start, E[0].t.ssize, E[1].t.rsize,
			E[0].t.nretrans, E[0].t.nout);
	if(now - start > max)
		bad(what);
	for(i = 0; i < 2; i++)
		tcbfree(&E[i].t);
	for(k = 0; k < nwire; k++)
		free(wire[k].data);
	return now - start;
}

int
main(int argc, char **argv)
{
	int rounds;

	if(argc < 3){
		fprintf(stderr, "usage: tcptest seed rounds [-v]\n");
		return 2;
	}
	theseed = strtoull(argv[1], nil, 10);
	rounds = atoi(argv[2]);
	verbose = argc > 3;
	theround = 0;
	if(rounds < 0){
		theround = -rounds;
		rounds = theround + 1;
		verbose = 2;
	}
	for(; theround < rounds; theround++){
		rnd = (theseed * 1000003 + theround + 1) * 0x9e3779b97f4a7c15ULL;
		for(int k = 0; k < 8; k++)
			next();
		round1();
	}
	if(verbose > 1)
		return 0;
	speed(20, 0, 0, 4000, "a path of 20 ms");
	speed(200, 0, 0, 15000, "a path of 200 ms");
	speed(20, 10, 0, 16000, "20 ms and a segment lost in a hundred");
	speed(100, 20, 0, 90000, "100 ms and a segment lost in fifty");
	speed(10, 0, 1000, 15000, "a megabyte a second");
	printf("%d rounds\n", rounds);
	return 0;
}
