/*
 * netmsgtest: the messages Torch takes from the network, DNS's and DHCP's
 * (lib/libip), on the host (docs/build.md, "Parser fuzzing"), built with
 * ASan and UBSan.
 *
 *	netmsgtest seed rounds
 *
 * Good messages are made, and must come apart into what was put in them.
 * Then they're damaged: bytes changed, cut short, lengths and compression
 * pointers made nonsense; each in a piece of memory just its size. Nothing
 * may be read outside it, what comes out must be well formed, and there
 * must be an end to it. Exits 1 at the first difference.
 */
#include <u.h>
#include <libc.h>
#include <ip.h>

enum {
	Maxmsg	= 2048,
};

static u64 rnd;
static u64 theseed;
static long theround;

static u32
below(u32 n)
{
	rnd ^= rnd << 13;
	rnd ^= rnd >> 7;
	rnd ^= rnd << 17;
	return n == 0 ? 0 : (u32)(rnd >> 11) % n;
}

static void
bad(char *why)
{
	printf("netmsgtest: seed %llu round %ld: %s\n", theseed, theround, why);
	exit(1);
}

static uchar*
label(uchar *p, char *name)
{
	char *dot;
	int n;

	while(*name != 0){
		dot = strchr(name, '.');
		n = dot != nil ? dot - name : (int)strlen(name);
		*p++ = n;
		memmove(p, name, n);
		p += n;
		name += n + (dot != nil);
	}
	*p++ = 0;
	return p;
}

static void
rname(char *buf)
{
	int parts, n, k;

	k = 0;
	for(parts = 1 + below(4); parts > 0; parts--){
		if(k > 0)
			buf[k++] = '.';
		for(n = 1 + below(12); n > 0; n--)
			buf[k++] = "abcXYZ019-"[below(10)];
	}
	buf[k] = 0;
}

static uchar*
rr(uchar *p, uchar *m, uchar *owner, int type, u32 ttl, uchar *data, int n)
{
	/* the owner by a pointer, as servers do, or not */
	if(owner != nil){
		hnputs(p, 0xc000 | (owner - m));
		p += 2;
	}
	hnputs(p, type);
	hnputs(p+2, 1);
	hnputl(p+4, ttl);
	hnputs(p+8, n);
	memmove(p+10, data, n);
	return p + 10 + n;
}

/* a message answering name, with n addresses, by way of an alias or not: its length */
static int
goodans(uchar *m, int id, char *name, int alias, u32 *addr, int n, u32 ttl)
{
	uchar *p, *owner, d[300], a[4];
	char other[128];
	int k, i;

	k = dnsquestion(m, id, name, Dnsa);
	if(k < 0)
		bad("a question that can't be asked");
	hnputs(m+2, 0x8180);
	hnputs(m+6, n + (alias ? 1 : 0));
	p = m + k;
	owner = m + 12;
	if(alias){
		rname(other);
		i = label(d, other) - d;
		owner = p + 12;
		p = rr(p, m, m + 12, Dnscname, ttl, d, i);
	}
	for(i = 0; i < n; i++){
		hnputl(a, addr[i]);
		p = rr(p, m, owner, Dnsa, ttl, a, 4);
	}
	return p - m;
}

static void
checkans(Dnsans *a)
{
	u32 ip;

	if(a->n < 0 || a->n > Dnsmax)
		bad("so many answers");
	for(int i = 0; i < a->n; i++){
		if(memchr(a->val[i], 0, sizeof a->val[i]) == nil)
			bad("an answer with no end");
		if(a->type == Dnsa && parseaddr(a->val[i], &ip) < 0)
			bad("an address that isn't one");
		for(char *s = a->val[i]; *s != 0; s++)
			if(*s <= ' ' || *s >= 0x7f)
				bad("a name that would break a line");
	}
}

static void
damage(uchar *m, int *n)
{
	int i, at;

	for(i = 1 + below(6); i > 0 && *n > 0; i--){
		at = below(*n);
		switch(below(6)){
		case 0:
			m[at] = below(256);
			break;
		case 1:
			m[at] = 0xc0 | below(4);
			break;
		case 2:
			m[at] = 0xff;
			break;
		case 3:
			*n = at;
			break;
		case 4:
			m[at] ^= 1 << below(8);
			break;
		case 5:
			/* a pointer, anywhere, to anywhere */
			if(at + 1 < *n)
				hnputs(m + at, 0xc000 | below(*n + 10));
			break;
		}
	}
}

/* a copy just its size, so that the sanitizer sees past its end */
static uchar*
exact(uchar *m, int n)
{
	uchar *c;

	c = malloc(n > 0 ? n : 1);
	memmove(c, m, n);
	return c;
}

static void
dns(void)
{
	static Dnsans a;
	uchar m[Maxmsg], *c;
	char name[128], s[Ipaddrlen];
	u32 addr[40], ttl;
	int id, n, k, i, r, alias;

	id = below(65536);
	rname(name);
	k = below(40);
	alias = below(2);
	ttl = below(3) == 0 ? below(10) : below(200000);
	for(i = 0; i < k; i++)
		addr[i] = below(0xffffffff);
	n = goodans(m, id, name, alias, addr, k, ttl);
	memset(&a, 0, sizeof a);
	strcpy(a.name, name);
	a.type = Dnsa;
	c = exact(m, n);
	if(dnsparse(c, n, id, &a) != 0)
		bad("a good answer isn't taken");
	if(a.n != (k < Dnsmax ? k : Dnsmax) || a.none)
		bad("not the answers there were");
	for(i = 0; i < a.n; i++)
		if(strcmp(a.val[i], ipfmt(addr[i], s)) != 0)
			bad("not the address there was");
	if(k > 0 && a.ttl != (ttl < Dnsmaxttl ? ttl : Dnsmaxttl))
		bad("not how long it's good for");
	if(dnsparse(c, n, id ^ 1, &a) != -1)
		bad("another's answer is taken");
	free(c);
	for(i = 0; i < 20; i++){
		n = goodans(m, id, name, alias, addr, k, ttl);
		damage(m, &n);
		c = exact(m, n);
		memset(&a, 0, sizeof a);
		strcpy(a.name, name);
		a.type = below(3) == 0 ? Dnsptr : Dnsa;
		r = dnsparse(c, n, id, &a);
		if(r < -1 || r > 1)
			bad("no such result");
		checkans(&a);
		free(c);
	}
}

static int
opt(uchar *p, int o, int n, void *v)
{
	p[0] = o;
	p[1] = n;
	memmove(p+2, v, n);
	return n + 2;
}

static void
checkstr(char *s, int n)
{
	if(memchr(s, 0, n) == nil)
		bad("a string with no end");
	for(; *s != 0; s++)
		if(*s <= ' ' || *s >= 0x7f || *s == '"' || *s == '#' || *s == '=')
			bad("a string that would break a line of ndb");
}

static void
dhcp(void)
{
	static uchar ea[] = {0x52, 0x54, 0, 1, 2, 3};
	uchar m[Maxmsg], good[Maxmsg], *c, b[16];
	u32 xid, addr, mask, gw;
	Dhcp d;
	int n, i, type;

	xid = below(0xffffffff);
	addr = 0x0a000000 | below(1<<24);
	mask = 0xffffffffU << (1 + below(24));
	gw = below(0xffffffff);
	type = 1 + below(8);
	dhcpbuild(good, ea, type, xid, 0, 0, 0);
	if(dhcpparse(good, Dhcplen, ea, xid, &d) != -1)
		bad("a request is taken for an answer");
	good[0] = 2;
	hnputl(good + 16, addr);
	n = 240;
	b[0] = type;
	n += opt(good + n, 53, 1, b);
	hnputl(b, mask);
	n += opt(good + n, 1, 4, b);
	hnputl(b, gw);
	n += opt(good + n, 3, 4, b);
	for(i = 0; i < 3; i++)
		hnputl(b + 4*i, 0x08080800 + i);
	n += opt(good + n, 6, 12, b);
	good[n++] = 0;
	n += opt(good + n, 12, 5, "tor#h");
	hnputl(b, 3600);
	n += opt(good + n, 51, 4, b);
	good[n++] = 255;
	c = exact(good, n);
	if(dhcpparse(c, n, ea, xid, &d) < 0)
		bad("a good answer isn't taken");
	if(d.type != type || d.addr != addr || d.mask != mask || d.gw != gw || d.ndns != 3 || d.dns[2] != 0x08080802 ||
	   d.lease != 3600 || strcmp(d.host, "torh") != 0)
		bad("not what it said");
	if(dhcpparse(c, n, ea, xid + 1, &d) != -1)
		bad("another's answer is taken");
	free(c);
	for(i = 0; i < 20; i++){
		memmove(m, good, Maxmsg);
		int k = n;
		/* the options more than the rest */
		if(below(2)){
			int t = k - 240;
			damage(m + 240, &t);
			k = 240 + t;
		}else
			damage(m, &k);
		c = exact(m, k);
		if(dhcpparse(c, k, ea, xid, &d) == 0){
			if(d.ndns < 0 || d.ndns > Dhcpmaxdns || maskbits(d.mask) < 0)
				bad("what it makes of damage makes no sense");
			checkstr(d.host, sizeof d.host);
			checkstr(d.domain, sizeof d.domain);
		}
		free(c);
	}
}

int
main(int argc, char **argv)
{
	long rounds;

	if(argc != 3){
		fprintf(stderr, "usage: netmsgtest seed rounds\n");
		return 2;
	}
	theseed = strtoull(argv[1], nil, 10);
	rounds = atol(argv[2]);
	for(theround = 0; theround < rounds; theround++){
		rnd = (theseed * 1000003 + theround + 1) * 0x9e3779b97f4a7c15ULL;
		for(int i = 0; i < 8; i++)
			below(1);
		dns();
		dhcp();
	}
	printf("%ld rounds\n", rounds);
	return 0;
}
