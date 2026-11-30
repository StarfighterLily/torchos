/*
 * ip.h: #I, the Internet protocols (docs/network.md, "The IP stack").
 *
 * One lock, iplock, is held by whoever is in the stack: the process that
 * brings a frame in, the one that writes, the timers'. It's a QLock, but
 * nothing waits while it's held (memory that can't be had is a packet
 * lost), and user memory is never touched with it: what's written is
 * copied in first, what's read copied out after. It isn't taken holding an
 * ilock; taken with it are an interface's (#l) and whatever a driver's
 * transmit takes, the heap's, and a Rendez's. The big lock isn't needed,
 * and may be taken first.
 *
 * Addresses are IPv4's, as numbers (10.0.2.15 is 0x0a00020f).
 */

typedef struct Conv Conv;
typedef struct Ipifc Ipifc;
typedef struct Ipin Ipin;
typedef struct Proto Proto;
typedef struct Rxq Rxq;

enum {
	Iphdrlen = 20,
	Ipmax	= 65535,
	Ttl	= 64,

	Pticmp	= 1,
	Pttcp	= 6,
	Ptudp	= 17,

	Nifaddr	= 8,		/* addresses an interface */
	Nroute	= 256,
	Maxconv	= 1024,		/* conversations a protocol */
	Loopmtu	= 16384,
	Rxbytes	= 256*1024,	/* memory the packets waiting in one may take (but TCP's, whose buffers are its own) */

	/* Conv.state */
	Cidle	= 0,
	Cannounced,
	Cconnected,

	Addrlen	= 16,		/* an address as text, with its 0 */
	Headers	= 52,		/* what UDP's headers puts before a datagram (Plan 9's Udphdr) */
};

#define Ipbcast	0xffffffffU
#define IPLOOP(a)	(((a) >> 24) == 127)
#define IPMULTI(a)	(((a) >> 28) == 0xe)

/* an interface: conversation x of the protocol ipifc */
struct Ipifc {
	int	x;
	int	bound;
	Ether	*ether;		/* nil: loopback */
	char	dev[64];	/* what bind named */
	int	mtu;
	struct {
		u32	addr;
		u32	mask;
	} a[Nifaddr];
	int	na;
	u64	in, out;
	u64	inerr, outerr;
};

/* a packet that's come, as it's given to a protocol: its Block begins after the IP header */
struct Ipin {
	Ipifc	*ifc;
	u32	src, dst;
	uchar	*hdr;		/* the IP header, before the Block's rp */
	int	bcast;		/* it was to more than us */
	int	ttl;
};

/* packets waiting to be read */
struct Rxq {
	Bqueue	q;
	usize	bytes;		/* of memory, not of data */
};

struct Conv {
	Proto	*p;
	int	x;		/* its number */
	int	inuse;		/* Chans open on it; iplock */
	int	state;
	u32	laddr, raddr;
	u16	lport, rport;
	int	ttl;
	int	headers;	/* udp's */
	char	*err;		/* why the last connect failed, or nil */
	Rxq	rx;
	Ipifc	*ifc;		/* ipifc's */
	struct Tcb *t;		/* tcp's */
	Conv	*listener;	/* tcp's: not yet taken from its listen */
	int	arrived;	/* it's connected, and waits to be */
	int	ring;		/* announced: one may have, since listen last looked */
	u64	callno;		/* calls are taken in order of it */

	QLock	cq;		/* one waiting for its connect */
	QLock	rq;		/* one reader */
	QLock	wq;		/* one writer */
	QLock	lq;		/* one listener */
	Rendez	cr, rr, wr, lr;
};

/*
 * A protocol. Each function but read and write is called with iplock
 * held, and may call error but for close, input and unreach.
 */
struct Proto {
	char	*name;
	int	num;		/* IP's, or -1 */
	char	*help;		/* what its conversations' ctl takes */
	int	listens;	/* it has listen */
	int	(*create)(Conv*);	/* -1 if there's no memory */
	void	(*connect)(Conv*);	/* its addresses have been set */
	void	(*announce)(Conv*);
	int	(*connecting)(Conv*);	/* connect isn't to return yet */
	void	(*close)(Conv*);	/* nobody has it open: 1 from done once it can go */
	int	(*done)(Conv*);
	void	(*destroy)(Conv*);
	int	(*reclaim)(void);	/* there are no more: one that needn't stay goes; 0 if none */
	long	(*read)(Conv*, void*, long);
	long	(*write)(Conv*, void*, long);
	int	(*status)(Conv*, char*, int);
	int	(*ctlstate)(Conv*, char*, int);	/* what connect and announce don't say, as commands */
	int	(*ctl)(Conv*, int, char**);	/* 0, or -1 for a command that isn't its */
	int	(*stats)(char*, int);
	void	(*input)(Ipin*, Block*);	/* takes the Block */
	void	(*unreach)(Ipin*, uchar *p, int n, char *err, int hard, int mtu);	/* n bytes of what we sent, after its IP header, can't get there; hard: nor ever will */

	Conv	*conv[Maxconv];
	int	nconv;		/* the highest there's been, and one */
};

extern QLock iplock;
extern Proto ipifcproto, icmpproto, udpproto, tcpproto;
extern Proto *protos[];		/* devip.c; ending with nil */

/* devip.c */
Conv*	newconv(Proto*);	/* iplock held; error if there's no room */
void	convfree(Conv*);	/* if nobody has it open and it's done */
void	rxput(Conv*, Block*);	/* for its reader, or dropped */
int	rxcreate(Conv*);	/* a Proto's create and destroy, for one that queues packets */
void	rxdestroy(Conv*);
long	rxread(Conv*, void*, long);	/* a packet, as much of it as fits */
int	lportused(Proto*, u32 laddr, u16 port);	/* is one announced there, or using it? */
u16	freeport(Proto*);	/* 0 if there are none */
void	ipkprocs(void);		/* the stack's processes, once it's used; the big lock held */

/* ipaux.c */
char*	ipstr(u32, char*);	/* as text, in Addrlen bytes: returns them */
char*	parseip(char*, u32*);	/* what comes after it, or nil if it isn't one */
u32	parsemask(char*);	/* 255.255.255.0 or /24; error */
u32	parseaddr(char*);	/* error */
int	parsenum(char*, int min, int max);	/* error */
u16	ipcksum(uchar*, usize, u32 sum);	/* the checksum of those bytes and sum, 16 bits at a time */
u32	pseudosum(u32 src, u32 dst, int proto, usize n);	/* of TCP's and UDP's pseudo-header */
int	maskbits(u32);		/* or -1 if it isn't a mask */

/* ipifc.c: interfaces and routes */
void	ipifcinit(void);
void	ifcbind(Conv*, char *what, char *dev, Ether*);	/* iplock held; error */
Ipifc*	etherifc(Ether*);	/* the interface bound to it, or nil */
int	ipself(u32);		/* is it an address of ours? */
int	ipselfbcast(u32);	/* a broadcast one, of a network we're on? */
Ipifc*	iproute(u32 dst, u32 *next);	/* where it goes, and to whom there; nil for no way */
u32	ipsrc(u32 dst);		/* our address, as seen from there; 0 for no way */
u32	ifcsrc(Ipifc*, u32 dst);	/* the one of its addresses nearest to dst */
int	routeread(char*, int);	/* iproute's text */
void	routectl(int, char**, char*);
int	selfread(char*, int);	/* ipselftab's */

/* arp.c */
void	arpsend(Ipifc*, u32 next, Block*);	/* to the machine at next on an Ethernet; the Block is an IP packet, and taken */
void	arpannounce(Ipifc*, u32 addr);
void	arpforget(Ipifc*);	/* an interface goes; nil: all of it */
int	arpread(char*, int);
void	arpctl(int, char**, char*);
u64	arptimer(u64 now);	/* when next, in ms; 0 never */
void	arpin(void*, Block*);	/* #l's: an ARP frame */

/* ip.c */
int	ipoput(Block*, int proto, u32 src, u32 dst, int ttl, int df);	/* takes a Block: -1 if there's no way there */
void	ipin(Ipifc*, Block*);	/* a packet, from its IP header */
void	ipetherin(void*, Block*);	/* #l's: an IP frame */
u64	fragtimer(u64 now);
int	ipstats(char*, int);
u64	ipnow(void);		/* milliseconds */
void	ipwake(u64 due);	/* a timer is to go off then: 0, never */

/* tcp.c */
u64	tcptimer(u64 now);
void	tcpmtu(void);		/* an interface's has changed */

/* netlog.c */
void	netloginit(void);

/* icmp.c */
void	icmpunreach(Ipin*, Block*, int type, int code);	/* to where it came from: it can't go on. The Block stays */
