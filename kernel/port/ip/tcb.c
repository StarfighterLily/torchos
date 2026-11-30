#include "tcpsys.h"
#include "tcb.h"

/*
 * TCP's engine (tcb.h): RFC 9293, with RTT estimation and retransmission
 * as RFC 6298, congestion control as RFC 5681 and 6582 (NewReno) and 3042
 * (limited transmit), window scaling, timestamps and PAWS as RFC 7323, and
 * the checks against forged resets and SYNs of RFC 5961.
 *
 * Data received out of order goes straight into its place in the receive
 * buffer, and ooo says which places are filled; there are no queues of
 * segments, so an end that sends a byte at a time uses no more memory than
 * another.
 */

enum {
	Rtoinit	= 1000,		/* RFC 6298, 2.1 */
	Rtolost	= 3000,		/* the same, if the SYN was sent again (RFC 6298, 5.7) */
	Rtomin	= 200,		/* less than its second, as everyone's is (setrto) */
	Rtomax	= 60*1000,
	Grain	= 10,		/* the clock's */
	Maxsyn	= 6,		/* SYNs sent: 63 seconds */
	Maxsynack = 5,
	Softtries = 3,		/* after so many, what ICMP says of the way there is believed */
	Maxrexmt = 12,		/* timeouts in a row: some four minutes */
	Ackms	= 40,		/* an acknowledgement waits this long for company */
	Persistmin = 500,
	Deadms	= 5*60*1000,	/* a probe of the window is answered by then, or there's nobody there */
	Msl2	= 60*1000,	/* TIME-WAIT, and FIN-WAIT-2 with nobody to read */
	Orphanms = 2*60*1000,	/* what's unsent when the program closes waits so long for the other end to take any of it */
	Probems	= 10*1000,	/* between keepalives once one's gone unanswered */
	Maxprobe = 9,
	Oldms	= 500,		/* less than anybody's keepalives are apart */
	Challenges = 10,	/* a second (RFC 5961, 7) */
	Pawsidle = 24*24*3600,	/* seconds after which an old timestamp says nothing (RFC 7323, 5.5) */
	Initsegs = 10,		/* RFC 6928 */
	Tsoptlen = 12,		/* timestamps, in each segment, padded */
};

char *tcpstate[] = {
	"Closed", "Listen", "Syn_sent", "Syn_received", "Established", "Finwait1", "Finwait2",
	"Close_wait", "Closing", "Last_ack", "Time_wait",
};

static char Erefused[] = "connection refused";
static char Ereset[] = "connection reset";
static char Etimedout[] = "connection timed out";
static char Enobuf[] = "out of memory";

static u32
min32(u32 a, u32 b)
{
	return a < b ? a : b;
}

static u32
max32(u32 a, u32 b)
{
	return a > b ? a : b;
}

/* it's over: nothing more is sent, and what's been received is still there to be read */
static void
ended(Tcb *t, char *err)
{
	t->err = err;		/* first: the state is looked at without a lock */
	__atomic_store_n(&t->state, Tclosed, __ATOMIC_RELEASE);
	t->rexmtdue = t->persistdue = t->ackdue = t->keepdue = t->waitdue = 0;
	if(t->sbuf != nil){
		/* a writer may be copying into it: it goes with the Tcb (tcbfree) */
		t->sr = t->sw;
	}
}

void
tcbfree(Tcb *t)
{
	if(t->sbuf != nil)
		tcpbuffree(t->sbuf, t->ssize);
	if(t->rbuf != nil)
		tcpbuffree(t->rbuf, t->rsize);
	t->sbuf = t->rbuf = nil;
}

void
tcbinit(Tcb *t, u32 iss, int mss)
{
	t->state = Tclosed;
	t->mss = mss;
	t->smss = Tcpdefmss < mss ? Tcpdefmss : mss;
	t->nagle = 1;
	t->iss = iss;
	t->suna = t->snxt = t->smax = t->recover = iss;
	t->ssize = t->rsize = Tcpbuf;
	t->rscale = Tcpscale;
	t->rto = Rtoinit;
	t->ssthresh = 0xffffffff;
	t->ts = 1;		/* until the other end's SYN hasn't any */
}

static int
getbufs(Tcb *t)
{
	if(t->sbuf == nil)
		t->sbuf = tcpbufalloc(t->ssize);
	if(t->rbuf == nil)
		t->rbuf = tcpbufalloc(t->rsize);
	return t->sbuf != nil && t->rbuf != nil ? 0 : -1;
}

/* what can be received past rw */
static u32
space(Tcb *t)
{
	return t->rsize - (u32)(t->rw - t->rr);
}

/*
 * The window to tell, and from now on the window told: as much as there's
 * room for, but not moved on until it can be by a lot (3.8.6.2.2).
 */
static u32
window(Tcb *t, int syn)
{
	u32 right, w;

	if(t->state == Tclosed || t->state == Tsynsent)
		return min32(t->rsize, 65535);
	right = t->rnxt + space(t);
	if(seqlt(right, t->radv + min32(t->rsize/2, t->mss)))
		right = seqlt(t->radv, t->rnxt) ? t->rnxt : t->radv;
	w = right - t->rnxt;
	if(syn)
		w = min32(w, 65535);
	else{
		/* rounded up, unless there isn't the room: down, the end would creep back with each segment */
		w = (w + (1<<t->rscale) - 1) >> t->rscale << t->rscale;
		if(w > space(t))
			w = space(t) >> t->rscale << t->rscale;
		w = min32(w >> t->rscale, 65535) << t->rscale;
	}
	t->radv = t->rnxt + w;
	return w;
}

static u32
tsnow(u64 now)
{
	return (u32)now;
}

/* a segment of len bytes of data from sequence number seq, with these flags; ACK too, once there's anything to */
static void
send(Tcb *t, u32 seq, u32 len, int flags, u64 now)
{
	Tcpseg s;
	u32 end;

	memset(&s, 0, sizeof s);
	s.seq = seq;
	s.len = len;
	s.off = t->sr + (u32)(seq - t->suna);
	s.wscale = -1;
	if(t->state != Tsynsent)
		flags |= Fack;
	s.flags = flags;
	if(flags & Fack)
		s.ack = t->rnxt;
	if(flags & Frst){
		s.len = 0;
		s.wnd = 0;
	}else if(flags & Fsyn){
		s.wnd = window(t, 1);
		s.mss = t->mss;
		s.wscale = t->rscale;
		if(t->state != Tsynsent && t->sscale < 0)
			s.wscale = -1;		/* it didn't offer, so nor may we (RFC 7323, 2.2) */
	}else
		s.wnd = window(t, 0) >> t->rscale;
	if(t->ts){
		s.ts = 1;
		s.tsval = tsnow(now);
		s.tsecr = flags & Fack ? t->tsrecent : 0;
	}
	end = seq + len + ((flags & Fsyn) != 0) + ((flags & Ffin) != 0);
	if(end != seq && (flags & Frst) == 0){
		if(seqlt(seq, t->smax))
			t->nretrans++;
		else if(!t->timing && !t->ts){
			t->timing = 1;
			t->rtseq = end;
			t->rtstart = now;
		}
		if(seqgt(end, t->smax))
			t->smax = end;
		if(t->rexmtdue == 0 && t->persistdue == 0)
			t->rexmtdue = now + t->rto;
		t->lastsent = now;
	}
	if(flags & Fack){
		t->racked = t->rnxt;
		t->ackdue = 0;
	}
	t->nout++;
	tcpsend(t, &s);
}

/*
 * Numbered past all that's been sent, whatever of it is being sent again:
 * an older number may be dropped as a duplicate, acknowledgement and all.
 * But not past the window, as a byte that probed it is.
 */
static void
sendack(Tcb *t, u64 now)
{
	u32 seq;

	seq = t->smax;
	if(seqgt(seq, t->suna + t->swnd))
		seq = t->suna + t->swnd;
	send(t, seq, 0, 0, now);
}

/* an answer to what may be forged (RFC 5961): so many a second, so as not to be a weapon */
static void
challenge(Tcb *t, u64 now)
{
	if(now - t->challengeat >= 1000){
		t->challengeat = now;
		t->nchallenge = 0;
	}
	if(t->nchallenge++ < Challenges)
		sendack(t, now);
}

/* a reset for a segment that acknowledges what was never sent (3.10.7.3) */
static void
reject(Tcb *t, Tcpseg *in)
{
	Tcpseg s;

	memset(&s, 0, sizeof s);
	s.seq = in->ack;
	s.flags = Frst;
	s.wscale = -1;
	tcpsend(t, &s);
}

/* the sequence number of the FIN we'll send, or have */
static u32
finseq(Tcb *t)
{
	return t->iss + 1 + (u32)t->sw;
}

/* has the FIN been acknowledged? */
static int
finacked(Tcb *t)
{
	return t->fin && seqgt(t->suna, finseq(t));
}

/* the bytes outstanding as far as congestion goes */
static u32
flight(Tcb *t)
{
	return t->smax - t->suna;
}

/*
 * The segment at suna again, whatever the windows say. How much: what was
 * sent, up to a segment, and the FIN if it comes after.
 */
static void
resend(Tcb *t, u64 now)
{
	u32 len;
	u64 n;

	n = t->sw - t->sr;
	len = min32(min32(n, t->smss), t->smax - t->suna);
	send(t, t->suna, len, t->fin && len == n && seqgt(t->smax, finseq(t)) ? Ffin : 0, now);
}

void
tcboutput(Tcb *t, u64 now)
{
	u32 out, wnd, room, len;
	u64 pos, avail;
	int fin, flags;

	if(t->state < Testab || t->state == Tfinwait2 || t->state == Ttimewait)
		return;
	/* after a silence nothing is known of the path any more (RFC 5681, 4.1) */
	if(t->suna == t->smax && now - t->lastsent > (u64)t->rto && t->cwnd > (u32)Initsegs*t->smss)
		t->cwnd = Initsegs*t->smss;
	for(;;){
		out = t->snxt - t->suna;
		pos = t->sr + out;
		if(pos > t->sw)
			break;			/* the FIN has gone */
		avail = t->sw - pos;
		wnd = t->cwnd;
		if(!t->recovering && (t->dupacks == 1 || t->dupacks == 2))
			wnd += t->dupacks * t->smss;	/* RFC 3042 */
		wnd = min32(wnd, t->swnd);
		room = wnd > out ? wnd - out : 0;
		len = min32(avail < (u64)t->smss ? (u32)avail : (u32)t->smss, room);
		fin = t->fin && len == avail;
		if(len == 0 && !fin)
			break;
		/* a short segment goes if it's the last, and nothing's outstanding to wait for (3.7.4) */
		if(len < (u32)t->smss && !fin && !(len == avail && (out == 0 || !t->nagle)) &&
		   !(len >= t->smaxwnd/2 && len > 0) && !seqlt(t->snxt, t->smax))
			break;
		flags = fin ? Ffin : 0;
		if(len == avail && len > 0)
			flags |= Fpsh;
		send(t, t->snxt, len, flags, now);
		t->snxt += len + (fin ? 1 : 0);
	}
	/* held by the window and with nothing out to bring it back: ask after it (3.8.6.1) */
	pos = t->sr + (u32)(t->snxt - t->suna);
	if(t->snxt == t->suna && pos < t->sw && t->rexmtdue == 0 && t->persistdue == 0){
		t->persists = 0;
		t->persistdue = now + max32(t->rto, Persistmin);
	}
}

/* the window has been shut, or too small to use, for a while: one byte past it, or what fits */
static void
persist(Tcb *t, u64 now)
{
	u32 len;
	int rto;

	if(t->sw == t->sr){
		t->persistdue = 0;
		return;
	}
	if(now - t->lastrecv > Deadms || (t->noreader && now - t->closedat > Orphanms && now - t->lastack > Orphanms)){
		tcbabort(t, Etimedout, now);
		return;
	}
	if(t->swnd > 0 && t->snxt == t->suna){
		len = min32(min32(t->sw - t->sr, t->swnd), t->smss);
		t->persistdue = 0;
		t->persists = 0;
		send(t, t->snxt, len, 0, now);
		t->snxt += len;
		return;
	}
	if(t->persists < 8)
		t->persists++;
	rto = max32(t->rto, Persistmin) << t->persists;
	t->persistdue = now + min32(rto, Rtomax);
	send(t, t->suna, 1, 0, now);	/* snxt stays: it isn't out until it's acknowledged */
}

/*
 * The floor is under the variation, not the whole: a long path as steady
 * as a short one has the other end's delayed acknowledgement to wait for too.
 */
static void
setrto(Tcb *t)
{
	t->rto = min32((t->srtt >> 3) + max32(Rtomin, t->rttvar), Rtomax);
}

/* a round trip took ms (RFC 6298, 2) */
static void
measured(Tcb *t, u64 ms)
{
	int r, d;

	r = ms > Rtomax ? Rtomax : (int)ms;
	if(r == 0)
		r = 1;
	if(t->srtt == 0){
		t->srtt = r << 3;
		t->rttvar = r << 1;
	}else{
		d = r - (t->srtt >> 3);
		t->srtt += d;
		if(d < 0)
			d = -d;
		t->rttvar += d - (t->rttvar >> 2);
	}
	setrto(t);
}

static u32
halfflight(Tcb *t)
{
	return max32(flight(t)/2, 2*t->smss);
}

/* nothing has been acknowledged for too long (RFC 6298, 5; RFC 5681, 3.1) */
static void
timeout(Tcb *t, u64 now)
{
	int max;

	max = t->state == Tsynsent ? Maxsyn : t->state == Tsynrcvd ? Maxsynack : Maxrexmt;
	/* an end that answers with no window isn't gone */
	if(t->swnd == 0 && t->state >= Testab && now - t->lastrecv <= 2*(u64)t->rto){
		if(t->nrexmt < max)
			t->nrexmt++;
	}else if(++t->nrexmt > max){
		ended(t, t->softerr != nil ? t->softerr : Etimedout);
		return;
	}
	if(t->noreader && now - t->closedat > Orphanms && now - t->lastack > Orphanms){
		tcbabort(t, Etimedout, now);
		return;
	}
	t->rto = min32(t->rto * 2, Rtomax);
	t->rexmtdue = now + t->rto;
	t->timing = 0;			/* Karn: an acknowledgement could be of either */
	if(t->state == Tsynsent || t->state == Tsynrcvd){
		send(t, t->iss, 0, Fsyn, now);
		return;
	}
	if(t->nrexmt == 1)
		t->ssthresh = halfflight(t);
	t->cwnd = t->smss;
	t->cacked = 0;
	t->dupacks = 0;
	t->recovering = 0;
	t->recover = t->smax;
	t->snxt = t->suna;
	if(t->swnd == 0){
		resend(t, now);		/* the window shut on what was out */
		return;
	}
	tcboutput(t, now);
}

u64
tcbdue(Tcb *t)
{
	u64 d[] = {t->rexmtdue, t->persistdue, t->ackdue, t->keepdue, t->waitdue};
	u64 due;

	due = 0;
	for(int i = 0; i < (int)nelem(d); i++)
		if(d[i] != 0 && (due == 0 || d[i] < due))
			due = d[i];
	return due;
}

static void
keepalive(Tcb *t, u64 now)
{
	if(t->state < Testab || t->state == Ttimewait || t->keep == 0){
		t->keepdue = 0;
		return;
	}
	/* what's out, or held by the window, is asked after already */
	if(now - t->lastrecv < t->keep || t->rexmtdue != 0 || t->persistdue != 0){
		t->nprobe = 0;
		t->keepdue = (now - t->lastrecv < t->keep ? t->lastrecv : now) + t->keep;
		return;
	}
	if(t->nprobe++ >= Maxprobe){
		tcbabort(t, Etimedout, now);
		return;
	}
	t->keepdue = now + min32(t->keep, Probems);
	send(t, t->suna - 1, 0, 0, now);	/* what it has had already: it must answer (3.8.4) */
}

void
tcbtimer(Tcb *t, u64 now)
{
	if(t->waitdue != 0 && now >= t->waitdue){
		ended(t, nil);
		return;
	}
	if(t->ackdue != 0 && now >= t->ackdue)
		sendack(t, now);
	if(t->rexmtdue != 0 && now >= t->rexmtdue)
		timeout(t, now);
	if(t->persistdue != 0 && now >= t->persistdue)
		persist(t, now);
	if(t->keepdue != 0 && now >= t->keepdue)
		keepalive(t, now);
}

/* what the other end's SYN says */
static void
options(Tcb *t, Tcpseg *s, u64 now)
{
	int mss;

	mss = s->mss != 0 ? s->mss : Tcpdefmss;
	if(mss < Tcpminmss)
		mss = Tcpminmss;
	t->ts = s->ts != 0;
	if(t->ts){
		t->tsrecent = s->tsval;
		t->tsrecentat = now;
	}
	if(s->wscale >= 0)
		t->sscale = s->wscale > 14 ? 14 : s->wscale;	/* RFC 7323, 2.3 */
	else{
		t->sscale = -1;
		t->rscale = 0;
	}
	t->smss = mss < t->mss ? mss : t->mss;
	if(t->ts)
		t->smss -= Tsoptlen;
	t->cwnd = Initsegs * t->smss;
	t->irs = s->seq;
	t->rnxt = s->seq + 1;
	t->radv = t->rnxt;
	t->racked = t->rnxt;
}

static int
established(Tcb *t, u64 now)
{
	if(getbufs(t) < 0){
		tcbabort(t, Enobuf, now);
		return -1;
	}
	t->state = Testab;
	t->recover = t->iss;
	if(t->nrexmt > 0)
		t->cwnd = t->smss;	/* the SYN, or its answer, was lost (RFC 5681, 3.1) */
	if(t->srtt != 0)
		setrto(t);
	else
		t->rto = t->nrexmt > 0 ? Rtolost : Rtoinit;
	t->nrexmt = 0;
	t->rexmtdue = 0;
	t->lastack = now;
	t->rdtime = now;
	if(t->keep != 0)
		t->keepdue = now + t->keep;
	if(t->fin)
		t->state = Tfinwait1;	/* closed while it was connecting */
	return 0;
}

void
tcbconnect(Tcb *t, u64 now)
{
	t->state = Tsynsent;
	t->lastrecv = now;
	t->snxt = t->iss + 1;
	send(t, t->iss, 0, Fsyn, now);
}

void
tcbaccept(Tcb *t, Tcpseg *s, u64 now)
{
	t->state = Tsynrcvd;
	t->lastrecv = now;
	options(t, s, now);
	t->swnd = t->smaxwnd = s->wnd;
	t->swl1 = s->seq;
	t->swl2 = t->iss;
	t->snxt = t->iss + 1;
	send(t, t->iss, 0, Fsyn, now);
}

/* a segment while we've sent a SYN and had nothing (3.10.7.3) */
static void
synsent(Tcb *t, Tcpseg *s, u64 now)
{
	if((s->flags & Fack) && (seqle(s->ack, t->iss) || seqgt(s->ack, t->smax))){
		if((s->flags & Frst) == 0)
			reject(t, s);
		return;
	}
	if(s->flags & Frst){
		if(s->flags & Fack)
			ended(t, Erefused);
		return;
	}
	if((s->flags & Fsyn) == 0)
		return;
	options(t, s, now);
	t->swnd = t->smaxwnd = s->wnd;	/* a SYN's is never scaled */
	t->swl1 = s->seq;
	t->swl2 = s->ack;
	if((s->flags & Fack) == 0){
		/* both at once */
		t->state = Tsynrcvd;
		t->rexmtdue = 0;
		send(t, t->iss, 0, Fsyn, now);
		return;
	}
	if(t->ts && s->tsecr != 0 && tsnow(now) - s->tsecr < Rtomax)
		measured(t, tsnow(now) - s->tsecr);
	else if(t->nrexmt == 0)
		measured(t, now - t->lastsent);
	t->timing = 0;
	t->suna = s->ack;
	if(established(t, now) < 0)
		return;
	sendack(t, now);
	tcboutput(t, now);
}

/* is n within the window we could take? (3.4, the second and third tests) */
static int
inwindow(Tcb *t, u32 n)
{
	u32 w;

	w = space(t);
	/* what's been told it may send, if that's more: its window isn't taken back */
	if(seqgt(t->radv, t->rnxt + w))
		w = t->radv - t->rnxt;
	return n - t->rnxt < w;
}

/*
 * Cut the segment to what's new and fits: 0, or -1 if it's no good at all
 * (and has been answered).
 */
static int
trim(Tcb *t, Tcpseg *s, int *acknow, u64 now)
{
	u32 dup, w;

	if(seqlt(s->seq, t->rnxt)){
		dup = t->rnxt - s->seq;
		if(dup > t->rsize){
			challenge(t, now);	/* older than any of ours could be: nothing in it is believed */
			return -1;
		}
		/*
		 * It's told again what it seems not to know (3.10.7.4). With
		 * nothing in it, it may be a keepalive's, which must be
		 * answered, or only an acknowledgement that's late: answers to
		 * those look to the other end like a segment lost, three of
		 * them, so there's one at most in Oldms.
		 */
		if(s->len > 0 || (s->flags & Ffin))
			*acknow = 1;
		else if(now - t->oldat >= Oldms){
			t->oldat = now;
			*acknow = 1;
		}
		if(s->len > 0)
			t->ndup++;
		if(dup > s->len || (dup == s->len && (s->flags & Ffin) == 0)){
			/* all of it has come before, and its FIN: but what it acknowledges may be new */
			s->flags &= ~Ffin;
			s->len = 0;
			return 0;
		}
		s->seq += dup;
		s->data += dup;
		s->len -= dup;
	}
	w = space(t);
	if(s->seq == t->rnxt){
		if(s->len > w){
			*acknow = 1;
			s->len = w;
			s->flags &= ~Ffin;
		}
		return 0;
	}
	if(s->seq - t->rnxt >= w){
		challenge(t, now);
		return -1;
	}
	if(s->seq - t->rnxt + s->len > w){
		s->len = w - (s->seq - t->rnxt);
		s->flags &= ~Ffin;
	}
	return 0;
}

/*
 * The window, if this segment is later than the one it was last told in
 * (3.10.7.4). One that acknowledges more is later whatever its sequence
 * number, which a retransmission's isn't: taken by that first (as RFC 9293
 * doesn't), or the window's end would move on with suna and past what was told.
 */
static void
newwindow(Tcb *t, Tcpseg *s, u32 wnd)
{
	if(seqlt(t->swl2, s->ack) || (t->swl2 == s->ack && seqle(t->swl1, s->seq))){
		t->swnd = wnd;
		t->smaxwnd = max32(t->smaxwnd, wnd);
		t->swl1 = s->seq;
		t->swl2 = s->ack;
		if(wnd != 0 && t->persistdue != 0 && wnd >= min32(t->sw - t->sr, t->smss)){
			t->persistdue = 0;
			t->persists = 0;
		}
	}
}

/* an acknowledgement of what's acknowledged already, in answer to something out of order (RFC 5681, 3.2; 6582) */
static void
dupack(Tcb *t, u64 now)
{
	t->dupacks++;
	if(t->recovering){
		t->cwnd += t->smss;
		return;
	}
	if(t->dupacks != 3 || seqle(t->suna, t->recover))
		return;
	t->ssthresh = halfflight(t);
	t->recover = t->smax;
	t->recovering = 1;
	t->timing = 0;
	resend(t, now);
	t->cwnd = t->ssthresh + 3*t->smss;
	t->rexmtdue = now + t->rto;
}

/* acked bytes more are: how the window grows (RFC 5681, 3.1, counting bytes as RFC 3465) */
static void
grow(Tcb *t, u32 acked)
{
	if(t->cwnd < t->ssthresh){
		t->cwnd += min32(acked, 2*t->smss);
		return;
	}
	t->cacked += acked;
	if(t->cacked >= t->cwnd){
		t->cacked -= t->cwnd;
		t->cwnd += t->smss;
	}
}

static void
newack(Tcb *t, Tcpseg *s, u64 now)
{
	u32 acked, out, data;
	int full;

	acked = s->ack - t->suna;
	t->lastack = now;
	out = flight(t);
	full = out + t->smss > t->cwnd;		/* the window's what held it back */
	if(t->ts && s->ts && s->tsecr != 0){
		if(tsnow(now) - s->tsecr < Rtomax)
			measured(t, tsnow(now) - s->tsecr);
	}else if(t->timing && seqge(s->ack, t->rtseq)){
		measured(t, now - t->rtstart);
	}
	if(t->timing && seqge(s->ack, t->rtseq))
		t->timing = 0;
	if(t->nrexmt != 0){
		t->nrexmt = 0;
		if(t->srtt != 0)
			setrto(t);
	}
	data = acked;
	if(data > t->sw - t->sr)
		data = t->sw - t->sr;	/* the rest is the FIN */
	t->sr += data;
	t->suna = s->ack;
	if(seqlt(t->snxt, t->suna))
		t->snxt = t->suna;
	t->persists = 0;
	if(t->recovering){
		if(seqge(t->suna, t->recover)){
			t->recovering = 0;
			t->cwnd = min32(t->ssthresh, max32(flight(t), t->smss) + t->smss);
			t->cacked = 0;
		}else{
			/* part of it: the next hole, and as much new as has left */
			resend(t, now);
			t->cwnd = t->cwnd > acked ? t->cwnd - acked : 0;
			if(acked >= (u32)t->smss)
				t->cwnd += t->smss;
			t->cwnd = max32(t->cwnd, t->smss);
		}
	}else if(full || t->cwnd < t->ssthresh)
		grow(t, acked);
	t->cwnd = min32(t->cwnd, 2*Tcpbufmax);
	t->dupacks = 0;
	t->rexmtdue = t->suna == t->smax ? 0 : now + t->rto;
	if(t->suna == t->smax)
		t->persistdue = 0;
}

static void
timewait(Tcb *t, u64 now)
{
	t->state = Ttimewait;
	t->rexmtdue = t->persistdue = t->keepdue = 0;
	t->waitdue = now + Msl2;
}

/* the acknowledgement in s: 0, or -1 if the segment's to be dropped */
static int
acked(Tcb *t, Tcpseg *s, u64 now)
{
	u32 wnd;

	if(seqgt(s->ack, t->smax)){
		challenge(t, now);
		return -1;
	}
	if(seqlt(s->ack, t->suna - t->smaxwnd)){
		challenge(t, now);	/* RFC 5961, 5 */
		return -1;
	}
	wnd = (u32)s->wnd << (t->sscale > 0 ? t->sscale : 0);
	if(s->ack == t->suna){
		if(s->len == 0 && (s->flags & Ffin) == 0 && wnd == t->swnd && wnd != 0 && t->smax != t->suna &&
		   t->state != Ttimewait)
			dupack(t, now);
		else if(wnd != t->swnd)
			t->dupacks = 0;
	}else if(seqgt(s->ack, t->suna))
		newack(t, s, now);
	newwindow(t, s, wnd);
	if(finacked(t))
		switch(t->state){
		case Tfinwait1:
			t->state = Tfinwait2;
			t->waitdue = now + Msl2;	/* nobody's left to read: it may not wait for ever */
			break;
		case Tclosing:
			timewait(t, now);
			break;
		case Tlastack:
			ended(t, nil);
			return -1;
		}
	return 0;
}

/* [s, e) has been put in the buffer, past rw: remembered, and rw moved over what's joined up. -1 if there's no room to remember */
static int
filled(Tcb *t, u64 s, u64 e)
{
	int i, j;

	/* the pieces it meets are i to j */
	for(i = 0; i < t->nooo && t->ooo[i].e < s; i++)
		;
	for(j = i; j < t->nooo && t->ooo[j].s <= e; j++)
		;
	if(i == j){
		if(s <= t->rw){
			t->rw = e;
			return 0;
		}
		if(t->nooo == Nooo)
			return -1;
		memmove(&t->ooo[i+1], &t->ooo[i], (t->nooo - i) * sizeof t->ooo[0]);
		t->ooo[i].s = s;
		t->ooo[i].e = e;
		t->nooo++;
		return 0;
	}
	if(t->ooo[i].s < s)
		s = t->ooo[i].s;
	if(t->ooo[j-1].e > e)
		e = t->ooo[j-1].e;
	if(s <= t->rw){
		t->rw = e;
		memmove(&t->ooo[0], &t->ooo[j], (t->nooo - j) * sizeof t->ooo[0]);
		t->nooo -= j;
		return 0;
	}
	t->ooo[i].s = s;
	t->ooo[i].e = e;
	memmove(&t->ooo[i+1], &t->ooo[j], (t->nooo - j) * sizeof t->ooo[0]);
	t->nooo -= j - i - 1;
	return 0;
}

/* n bytes into the receive buffer from byte off */
static void
ringput(Tcb *t, u64 off, uchar *p, u32 n)
{
	u32 at, k;

	at = off % t->rsize;
	k = min32(n, t->rsize - at);
	memmove(t->rbuf + at, p, k);
	memmove(t->rbuf, p + k, n - k);
}

/* s's data, trimmed to what's new and fits */
static void
received(Tcb *t, Tcpseg *s, int *acknow, u64 now)
{
	u64 off;

	off = t->rw + (u32)(s->seq - t->rnxt);
	if(t->finseen && off + s->len > t->finat){
		*acknow = 1;
		return;			/* past its own end */
	}
	if(off != t->rw || t->nooo > 0)
		*acknow = 1;		/* to say what's missing, or that it's come (RFC 5681, 4.2) */
	if(off != t->rw)
		t->nahead++;
	ringput(t, off, s->data, s->len);
	if(filled(t, off, off + s->len) < 0)
		return;
	t->rnxt = t->irs + 1 + (u32)t->rw;
	if(t->rnxt - t->racked >= 2u*t->smss)
		*acknow = 1;
	else if(t->ackdue == 0)
		t->ackdue = now + Ackms;
}

/* the other end has no more to send, and all it sent has come */
static void
finished(Tcb *t, u64 now)
{
	t->eof = 1;
	t->rnxt++;
	switch(t->state){
	case Testab:
		t->state = Tclosewait;
		break;
	case Tfinwait1:
		t->state = Tclosing;	/* ours hasn't been acknowledged, or it'd be Finwait2 */
		break;
	case Tfinwait2:
		timewait(t, now);
		break;
	}
}

void
tcbinput(Tcb *t, Tcpseg *s, u64 now)
{
	u32 seq;
	int acknow;

	t->nin++;
	if(t->state == Tclosed)
		return;
	t->lastrecv = now;
	if(t->nprobe > 0){
		t->nprobe = 0;
		t->keepdue = now + t->keep;
	}
	if(t->state == Tsynsent){
		synsent(t, s, now);
		return;
	}
	/* an old segment, that a sequence number come round again makes look new (RFC 7323, 5) */
	if(t->ts && s->ts && (s->flags & Frst) == 0 && seqlt(s->tsval, t->tsrecent) &&
	   now - t->tsrecentat < (u64)Pawsidle*1000){
		challenge(t, now);
		return;
	}
	if(s->flags & Frst){
		/* RFC 5961, 3.2: one that's only near may be a guess */
		if(t->state == Ttimewait)
			return;			/* RFC 1337 */
		if(s->seq == t->rnxt)
			ended(t, t->state == Tsynrcvd ? Erefused : Ereset);
		else if(inwindow(t, s->seq))
			challenge(t, now);
		return;
	}
	if(s->flags & Fsyn){
		if(t->state == Tsynrcvd && s->seq == t->irs && (s->flags & Fack) == 0)
			send(t, t->iss, 0, Fsyn, now);	/* ours was lost */
		else if(t->state == Tsynrcvd && s->seq == t->irs && s->ack == t->iss + 1){
			/* both at once: theirs is a SYN and ACK, and ours may be lost */
			s->flags &= ~Fsyn;
			s->seq++;
			goto ok;
		}else
			challenge(t, now);
		return;
	}
ok:
	acknow = 0;
	seq = s->seq;
	if(trim(t, s, &acknow, now) < 0)
		return;
	if((s->flags & Fack) == 0)
		return;
	/* RFC 7323, 4.3: from a segment that covers what we last acknowledged */
	if(t->ts && s->ts && seqge(s->tsval, t->tsrecent) && seqle(seq, t->racked)){
		t->tsrecent = s->tsval;
		t->tsrecentat = now;
	}
	if(t->state == Tsynrcvd){
		if(s->ack != t->iss + 1 && (seqle(s->ack, t->iss) || seqgt(s->ack, t->smax))){
			reject(t, s);
			return;
		}
		t->suna = s->ack;
		t->swnd = (u32)s->wnd << (t->sscale > 0 ? t->sscale : 0);
		t->smaxwnd = t->swnd;
		t->swl1 = s->seq;
		t->swl2 = s->ack;
		if(t->ts && s->ts && s->tsecr != 0 && tsnow(now) - s->tsecr < Rtomax)
			measured(t, tsnow(now) - s->tsecr);
		if(established(t, now) < 0)
			return;
	}else if(acked(t, s, now) < 0)
		return;
	if(t->state == Ttimewait){
		if(s->flags & Ffin)
			t->waitdue = now + Msl2;
		if(acknow || (s->flags & Ffin) || s->len > 0)
			challenge(t, now);
		return;
	}
	if(s->len > 0 && !t->eof){
		if(t->noreader){
			/* what's come will never be read: it must be told (3.6.1) */
			tcbabort(t, Ereset, now);
			return;
		}
		received(t, s, &acknow, now);
	}
	if((s->flags & Ffin) && !t->eof){
		acknow = 1;
		if(!t->finseen){
			t->finseen = 1;
			t->finat = t->rw + (u32)(s->seq + s->len - t->rnxt);
			if(seqlt(s->seq + s->len, t->rnxt))
				t->finat = t->rw;
		}
	}
	if(t->finseen && !t->eof && t->rw >= t->finat){
		acknow = 1;
		finished(t, now);
	}
	if(acknow)
		sendack(t, now);
	tcboutput(t, now);
}

void
tcbclose(Tcb *t, u64 now)
{
	if(t->noreader)
		return;
	t->noreader = 1;
	t->closedat = now;
	t->keep = 0;
	t->keepdue = 0;
	switch(t->state){
	case Tsynsent:
		ended(t, nil);
		return;
	case Tsynrcvd:
	case Testab:
	case Tclosewait:
		break;
	default:
		return;
	}
	/* what's not been read never will be: it isn't to think it was (RFC 2525, 2.17) */
	if(t->rw != t->rr){
		tcbabort(t, nil, now);
		return;
	}
	t->fin = 1;
	if(t->state == Testab)
		t->state = Tfinwait1;
	else if(t->state == Tclosewait)
		t->state = Tlastack;
	tcboutput(t, now);
}

void
tcbabort(Tcb *t, char *err, u64 now)
{
	switch(t->state){
	case Tclosed:
		return;
	case Tsynsent:
	case Ttimewait:
		break;
	default:
		send(t, t->smax, 0, Frst, now);
	}
	ended(t, err);
}

void
tcbunreach(Tcb *t, char *err, int hard, u64 now)
{
	USED(now);
	/* once it's connected it's no more than a hint: the path may come back (3.9.2.2) */
	if(t->state != Tsynsent)
		return;
	if(hard || t->nrexmt >= Softtries)
		ended(t, err);
	else
		t->softerr = err;
}

void
tcbsetmss(Tcb *t, int mss, u64 now)
{
	if(t->ts)
		mss -= Tsoptlen;
	if(mss < Tcpminmss || mss >= t->smss || t->state < Testab)
		return;
	t->smss = mss;
	t->cwnd = max32(t->cwnd, t->smss);
	t->snxt = t->suna;
	t->timing = 0;
	tcboutput(t, now);
}

usize
tcbcanread(Tcb *t)
{
	return t->rw - t->rr;
}

uchar*
tcbrpiece(Tcb *t, usize off, usize *n)
{
	u32 at;

	at = (t->rr + off) % t->rsize;
	if(*n > t->rsize - at)
		*n = t->rsize - at;
	return t->rbuf + at;
}

/* twice the buffer, its bytes from r to w in their new places; 0 if there's no memory for it */
static uchar*
bigger(uchar *old, u32 size, u64 r, u64 w)
{
	uchar *new;
	u32 k, at, to, n;

	new = tcpbufalloc(2*size);
	if(new == nil)
		return nil;
	for(; r < w; r += n){
		at = r % size;
		to = r % (2*size);
		k = min32(size - at, 2*size - to);
		n = w - r < k ? (u32)(w - r) : k;
		memmove(new + to, old + at, n);
	}
	tcpbuffree(old, size);
	return new;
}

/* n bytes have been read: the window may open, and the buffer grow if they're read faster than it holds */
void
tcbrdone(Tcb *t, usize n, u64 now)
{
	uchar *b;
	u32 was, rtt;

	t->rr += n;
	if(t->state < Testab || t->rbuf == nil)
		return;
	rtt = max32(t->srtt >> 3, Grain);
	if(now - t->rdtime >= rtt){
		if(t->rr - t->rdmark > t->rsize/2 && t->rsize < Tcpbufmax && t->rscale != 0 && !t->eof &&
		   (b = bigger(t->rbuf, t->rsize, t->rr, t->nooo > 0 ? t->ooo[t->nooo-1].e : t->rw)) != nil){
			t->rbuf = b;
			t->rsize *= 2;
		}
		t->rdmark = t->rr;
		t->rdtime = now;
	}
	if(t->eof)
		return;
	was = t->radv - t->rnxt;
	if(seqlt(t->radv, t->rnxt))
		was = 0;
	/* said when it's by two segments, or by half of what there is (3.8.6.2.2) */
	if(space(t) >= was + min32(2*t->mss, t->rsize/2))
		sendack(t, now);
}

usize
tcbcanwrite(Tcb *t)
{
	if(t->sbuf == nil || t->fin)
		return 0;
	return t->ssize - (t->sw - t->sr);
}

uchar*
tcbwpiece(Tcb *t, usize off, usize *n)
{
	u32 at;

	at = (t->sw + off) % t->ssize;
	if(*n > t->ssize - at)
		*n = t->ssize - at;
	return t->sbuf + at;
}

void
tcbwdone(Tcb *t, usize n, u64 now)
{
	uchar *b;

	if(t->state < Testab || t->fin)
		return;
	t->sw += n;
	/* full, and it's the buffer that holds it back: more, for a long path */
	if(t->sw - t->sr == t->ssize && t->ssize < Tcpbufmax && t->cwnd >= t->ssize/2 && t->swnd >= t->ssize/2 &&
	   (b = bigger(t->sbuf, t->ssize, t->sr, t->sw)) != nil){
		t->sbuf = b;
		t->ssize *= 2;
	}
	tcboutput(t, now);
}

void
tcbcopy(Tcb *t, Tcpseg *s, uchar *p)
{
	u32 at, k;

	at = s->off % t->ssize;
	k = min32(s->len, t->ssize - at);
	memmove(p, t->sbuf + at, k);
	memmove(p + k, t->sbuf, s->len - k);
}
