/*
 * ip.h: libip, for programs that speak of the network's addresses
 * (docs/userland.md, "Libraries"; ip(2)). Addresses are IPv4's, as
 * numbers: 10.0.2.15 is 0x0a00020f. Needs <u.h> and <libc.h> first.
 */

enum {
	Ipaddrlen = 16,		/* an address as text, with its 0 */
	Etheraddrlen = 6,
	Udpheaders = 52,	/* what UDP's headers puts before a datagram */
};

char*	ipfmt(u32, char*);	/* as text, in Ipaddrlen bytes: returns them */
char*	parseip(char*, u32*);	/* what comes after it, or nil if it isn't one */
int	parseaddr(char*, u32*);	/* the whole of it: 0, or -1 */
u32	classmask(u32);		/* the mask an address of its class had */
int	maskbits(u32);		/* or -1 if it isn't a mask */
u16	ipcksum(uchar*, long, u32 sum);	/* the Internet checksum of the bytes and sum */
int	myetheraddr(uchar*, char *dir);	/* of /net/ether0, say: 0, or -1 */
u32	udpgetip(uchar*);	/* an address as UDP's headers have it: 0 if it isn't IPv4's */
void	udpputip(uchar*, u32);

u16	nhgets(uchar*);		/* numbers as packets have them, the high byte first */
u32	nhgetl(uchar*);
void	hnputs(uchar*, u16);
void	hnputl(uchar*, u32);

/*
 * ndb: the network database (docs/network.md, "Names"; ndb(6)), files of
 * entries, each attr=value pairs on a line and the lines indented under it.
 */
typedef struct Ndbtuple Ndbtuple;
typedef struct Ndb Ndb;
struct Ndbtuple {
	char	attr[32];
	char	val[128];
	Ndbtuple *next;		/* in the entry */
};
struct Ndb {
	Ndbtuple **entry;
	int	n;
};
Ndb*	ndbopen(char **files);	/* the entries of these files, ending with nil, those that are there; nil if there's no memory */
void	ndbclose(Ndb*);
Ndbtuple*	ndbsearch(Ndb*, int *at, char *attr, char *val);	/* the next entry from *at with that pair (val nil: any), or nil */
char*	ndbget(Ndbtuple*, char *attr);	/* an entry's first value, or nil */

/* dnsmsg.c: DNS's messages (RFC 1035) */
enum {
	Dnsname	= 255,
	Dnsmax	= 32,		/* answers kept for a question */
	Dnsmaxttl = 24*3600,
	Dnsnottl = 60,		/* how long a name that doesn't exist is one that doesn't */

	/* what's asked for */
	Dnsa	= 1,
	Dnscname = 5,
	Dnsptr	= 12,
};
typedef struct Dnsans Dnsans;
struct Dnsans {
	char	name[Dnsname+1];	/* asked about */
	int	type;
	int	n;
	char	val[Dnsmax][Dnsname+1];
	u32	ttl;		/* seconds it's good for */
	int	none;		/* the name doesn't exist */
};
int	dnsquestion(uchar*, int id, char *name, int type);	/* into 512 bytes: its length, or -1 */
int	dnsparse(uchar*, int n, int id, Dnsans*);	/* the answers to a's name and type: 0, 1 if they're cut short, -1 if it isn't them */
int	dnssame(char*, char*);	/* the same name, as DNS has it */

/* dhcpmsg.c: DHCP's (RFC 2131) */
enum {
	Dhcplen	= 548,		/* one of ours */
	Dhcpmaxdns = 4,

	/* a message's type */
	Dhcpdiscover = 1,
	Dhcpoffer,
	Dhcprequest,
	Dhcpdecline,
	Dhcpack,
	Dhcpnak,
};
typedef struct Dhcp Dhcp;
struct Dhcp {
	int	type;		/* 0: it doesn't say */
	u32	addr;
	u32	mask;
	u32	server;
	u32	gw;
	u32	dns[Dhcpmaxdns];
	int	ndns;
	u32	ntp;
	u32	lease;		/* seconds; 0: it doesn't say */
	char	host[64];
	char	domain[128];
};
void	dhcpbuild(uchar*, uchar *ea, int type, u32 xid, u32 ciaddr, u32 addr, u32 server);	/* Dhcplen bytes */
int	dhcpparse(uchar*, int n, uchar *ea, u32 xid, Dhcp*);	/* -1 if it's no good, or not the answer to ours */
