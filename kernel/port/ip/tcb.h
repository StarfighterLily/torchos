/*
 * tcb.h: TCP's engine (tcb.c): one end of one connection, from segments
 * and the program's reads and writes to segments. It knows nothing of IP,
 * of processes or of locks: the kernel's tcp.c calls it holding iplock, and
 * the host's test (tests/host/tcptest.c) calls it on both ends of a wire
 * that loses, repeats and reorders. Whoever calls it provides tcpsend,
 * tcpbufalloc and tcpbuffree, says what time it is (milliseconds, from any
 * beginning but 0), and calls tcbtimer by the time tcbdue says.
 *
 * Section numbers are RFC 9293's unless another's is named.
 */

typedef struct Tcb Tcb;
typedef struct Tcpseg Tcpseg;

enum {
	/* a connection's state (3.3.2); Tlisten is the kernel's, which the engine never has */
	Tclosed,
	Tlisten,
	Tsynsent,
	Tsynrcvd,
	Testab,
	Tfinwait1,
	Tfinwait2,
	Tclosewait,
	Tclosing,
	Tlastack,
	Ttimewait,

	/* a segment's flags (3.1) */
	Ffin	= 1,
	Fsyn	= 2,
	Frst	= 4,
	Fpsh	= 8,
	Fack	= 16,

	Tcpbuf	= 64*1024,	/* each way, to begin with */
	Tcpbufmax = 1024*1024,	/* and as far as it grows */
	Tcpscale = 5,		/* the window's scale we offer (RFC 7323, 2): 1 MB in 16 bits, and some */
	Tcpdefmss = 536,	/* what the other end takes, if it doesn't say (3.7.1) */
	Tcpminmss = 64,		/* a smaller one is an attack, or a mistake */
	Nooo	= 32,		/* pieces received ahead of one that's missing */
};

struct Tcpseg {
	u32	seq;
	u32	ack;
	u16	wnd;		/* as the header has it: not scaled */
	u16	flags;
	u16	mss;		/* the options: 0, none */
	s16	wscale;		/* -1, none */
	u32	ts;		/* has timestamps: */
	u32	tsval;
	u32	tsecr;
	u32	len;		/* of data: */
	uchar	*data;		/* received */
	u64	off;		/* or to send: where it is in what's been written (tcbcopy) */
};

struct Tcb {
	int	state;
	char	*err;		/* why it ended, or nil: it was closed */
	void	*aux;		/* the caller's */
	int	mss;		/* the most data it's to be sent in one segment, timestamps included */
	int	nagle;		/* small segments wait for what's outstanding */
	u32	keep;		/* probe after this many ms of silence; 0, never */

	/*
	 * Sending. Counts of bytes are 64 bits from the connection's start;
	 * byte n has sequence number iss+1+n. What's written and not
	 * acknowledged, [sr, sw), is in sbuf, byte n at n%ssize.
	 */
	u32	iss;
	u32	suna;		/* the oldest not acknowledged */
	u32	snxt;		/* the next to send: behind smax after a timeout */
	u32	smax;		/* the next never sent */
	u32	swnd;		/* the other end's window */
	u32	swl1, swl2;	/* the segment it came in (3.10.7.4) */
	u32	smaxwnd;	/* the largest it's been */
	int	sscale;
	int	smss;		/* the most data in a segment */
	uchar	*sbuf;
	u32	ssize;
	u64	sr, sw;
	int	fin;		/* the program has closed: a FIN comes after the data */

	/* congestion (RFC 5681, 6582) */
	u32	cwnd, ssthresh;
	u32	cacked;		/* acknowledged, towards the next increase */
	int	dupacks;
	int	recovering;
	u32	recover;

	/* the round trip and the timeout (RFC 6298), in ms */
	int	srtt;		/* times 8; 0 before there's been a measurement */
	int	rttvar;		/* times 4 */
	int	rto;
	int	nrexmt;		/* timeouts since something was acknowledged */
	int	timing;		/* the segment ending at rtseq, sent at rtstart */
	u32	rtseq;
	u64	rtstart;
	u64	lastsent;
	u64	lastrecv;
	u64	lastack;	/* when something more was acknowledged */
	u64	closedat;	/* when the program closed */
	char	*softerr;	/* what ICMP has said meanwhile */
	int	nprobe;		/* of the keepalive's */

	/* when to do things; 0, not to */
	u64	rexmtdue;
	u64	persistdue;
	u64	ackdue;
	u64	keepdue;
	u64	waitdue;
	int	persists;

	/* receiving: byte n has sequence number irs+1+n; [rr, rw) is there to be read */
	u32	irs;
	u32	rnxt;
	u32	radv;		/* the window's end as last told */
	u32	racked;		/* rnxt as last told */
	int	rscale;
	uchar	*rbuf;
	u32	rsize;
	u64	rr, rw;
	struct {
		u64	s, e;
	} ooo[Nooo];		/* what's come beyond rw, in order, none touching */
	int	nooo;
	int	finseen;	/* a FIN has come, after byte finat; maybe before what's before it */
	u64	finat;
	int	eof;		/* and it's been reached */
	int	noreader;	/* the program has closed */
	u64	rdmark;		/* how fast it reads: rr, at rdtime */
	u64	rdtime;

	int	ts;		/* timestamps agreed */
	u32	tsrecent;
	u64	tsrecentat;
	int	nchallenge;	/* sent in the second beginning at challengeat */
	u64	challengeat;
	u64	oldat;		/* an old segment with nothing in it was last answered */

	/* what's happened, for status */
	u64	nin, nout;	/* segments */
	u64	nretrans;
	u64	ndup;		/* segments of what had already come */
	u64	nahead;		/* and of what came before its turn */
};

#define seqlt(a, b)	((s32)((a)-(b)) < 0)
#define seqle(a, b)	((s32)((a)-(b)) <= 0)
#define seqgt(a, b)	((s32)((a)-(b)) > 0)
#define seqge(a, b)	((s32)((a)-(b)) >= 0)

extern char *tcpstate[];	/* names, as status gives them */

/* the caller's */
void	tcpsend(Tcb*, Tcpseg*);		/* one segment to the other end */
void*	tcpbufalloc(u32 n);		/* a buffer; nil if there's no memory */
void	tcpbuffree(void*, u32 n);

void	tcbinit(Tcb*, u32 iss, int mss);	/* a Tcb that's all zeros */
void	tcbconnect(Tcb*, u64 now);	/* send a SYN */
void	tcbaccept(Tcb*, Tcpseg*, u64 now);	/* one has come */
void	tcbinput(Tcb*, Tcpseg*, u64 now);
void	tcboutput(Tcb*, u64 now);	/* send what can be */
u64	tcbdue(Tcb*);			/* 0: never */
void	tcbtimer(Tcb*, u64 now);
void	tcbclose(Tcb*, u64 now);	/* the program has finished with it, both ways */
void	tcbabort(Tcb*, char *err, u64 now);	/* a reset, if the other end knows of it */
void	tcbunreach(Tcb*, char *err, int hard, u64 now);	/* ICMP says it can't be reached: fatal only while connecting, and if it's hard or goes on */
void	tcbsetmss(Tcb*, int mss, u64 now);	/* ICMP says the path takes no more than this */
void	tcbfree(Tcb*);			/* its buffers */

/*
 * The program's bytes: a piece of memory holding those from byte off of
 * what's there (or where those go), at most *n of them, until done says
 * they've been taken (or put). Only done is called with the engine's
 * caller's lock: one reader and one writer may copy without it.
 */
usize	tcbcanread(Tcb*);
uchar*	tcbrpiece(Tcb*, usize off, usize *n);
void	tcbrdone(Tcb*, usize n, u64 now);
usize	tcbcanwrite(Tcb*);
uchar*	tcbwpiece(Tcb*, usize off, usize *n);
void	tcbwdone(Tcb*, usize n, u64 now);
void	tcbcopy(Tcb*, Tcpseg*, uchar*);	/* the data of a segment being sent */
