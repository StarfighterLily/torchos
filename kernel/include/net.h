/*
 * net.h: packets and network interfaces, for the Ethernet drivers, #l
 * (devether.c) and #I (port/ip).
 */

typedef struct Block Block;
typedef struct Bqueue Bqueue;
typedef struct Ether Ether;

/*
 * A packet, or a piece of one: the bytes from rp to wp, in one piece of
 * memory that's physically contiguous, so a driver can give it to its
 * device. A new one has Bhdr bytes free before rp, for the headers each
 * layer puts in front of what it's given (blockpush).
 */
enum {
	Bhdr	= 128,
};
struct Block {
	Block	*next;		/* on a queue */
	uchar	*rp;
	uchar	*wp;
	uchar	*base;		/* the memory: [base, lim) */
	uchar	*lim;
};
#define BLEN(b)	((usize)((b)->wp - (b)->rp))

/* blocks waiting, up to max of them: a packet more is dropped. The owner's lock guards it, or one of its own */
struct Bqueue {
	Block	*head, *tail;
	int	n;
	int	max;
};

/* block.c */
Block*	blockalloc(usize n);	/* room for n bytes after rp; nil if there's no memory */
void	blockfree(Block*);	/* nil does nothing */
Block*	blockcopy(Block*);	/* nil if there's no memory */
usize	blocksize(Block*);	/* the memory it takes */
uchar*	blockpush(Block*, usize n);	/* n bytes more at the front, not cleared: its new rp */
int	bqput(Bqueue*, Block*);	/* -1, the block freed, if it's full */
Block*	bqget(Bqueue*);		/* the oldest, or nil */
void	bqflush(Bqueue*);

/* every number in a packet is big-endian */
static inline u16
nhgets(uchar *p)
{
	return p[0]<<8 | p[1];
}

static inline u32
nhgetl(uchar *p)
{
	return (u32)p[0]<<24 | p[1]<<16 | p[2]<<8 | p[3];
}

static inline void
hnputs(uchar *p, u16 v)
{
	p[0] = v>>8;
	p[1] = v;
}

static inline void
hnputl(uchar *p, u32 v)
{
	p[0] = v>>24;
	p[1] = v>>16;
	p[2] = v>>8;
	p[3] = v;
}

/*
 * devether.c: #l, the Ethernet interfaces (docs/network.md). A driver
 * fills in an Ether for each card it finds and gives it to etheradd, which
 * names it. start makes its kernel process, which hands each frame
 * received to etheriq, which takes the Block. A frame to send is put on oq and the driver's
 * transmit called, which takes as many as its device has room for with
 * etheroget; as room comes the driver takes more. transmit may be called
 * on any CPU, in a process, holding no ilock; it must not sleep.
 */
enum {
	Eaddrlen = 6,
	Etherhdr = 14,		/* destination, source, type */
	Ethermin = 60,		/* the shortest frame, without its check sequence */
	Ethermtu = 1500,
	Ethermax = Etherhdr + Ethermtu,
	Vlantag	= 4,		/* a frame that came with one is that much longer */

	Netherfile = 16,	/* conversations an interface */
	Nether	= 8,
	Npayload = 4,		/* users of it in the kernel */
	Etherround = 64,

	ETarp	= 0x806,
	ETip	= 0x800,
};
struct Ether {
	char	name[KNAMELEN];	/* ether0 */
	char	model[KNAMELEN];
	uchar	ea[Eaddrlen];
	int	link;		/* is there a cable? */
	int	gone;		/* its driver, a program, has */
	int	mbps;		/* 0: not known */
	int	(*start)(Ether*);	/* once there can be processes; -1 if there's no memory */
	void	(*transmit)(Ether*);
	void	(*promisc)(Ether*, int on);	/* take every frame, or only those for ea and broadcasts */
	int	(*ifstat)(Ether*, char *buf, int n);	/* what's the card's own to say, as text; or nil */
	void	*ctlr;		/* the driver's */

	/* what's happened, changed atomically */
	u64	inpkts, outpkts;
	u64	inbytes, outbytes;
	u64	overflows;	/* frames dropped for want of a place to keep them */
	u64	errs;		/* frames the card says came damaged */

	/* devether.c's */
	int	n;		/* its index in #l */
	Lock	ol;
	Bqueue	oq;
	QLock	lk;		/* its conversations being opened and closed, and ctl */
	Lock	fl;		/* file, for etheriq */
	struct Netherf *file[Netherfile];
	int	nprom;		/* how many of those want every frame */
	struct {
		int	type;
		void	(*f)(void*, Block*);
		void	*arg;
	} kuser[Npayload];
	struct {
		int	drop, reorder, dup;	/* chances in 10,000, for tests */
		Block	*held[2];	/* a frame overtaken, in and out */
	} fault;
};
void	etherturn(int more);	/* a driver's process has done a round of Etherround frames, and there are more */
int	etheradd(Ether*);	/* -1 if there's no room for more */
void	etheriq(Ether*, Block*);	/* a frame received */
void	etheroq(Ether*, Block*);	/* a frame to send, its header whole: the Block is taken */
Block*	etheroget(Ether*);	/* for a driver's transmit: the next frame to send, or nil */
Ether*	etherchan(Chan*);	/* the interface whose directory in #l the Chan is, or nil */
int	etherkuse(Ether*, int type, void (*f)(void*, Block*), void *arg);	/* frames of this type to f, which takes them; nil: no more. -1 if there's no room */
