#include <u.h>
#include <libc.h>
#include <ip.h>

/*
 * snoopy [-pqx] [-n count] [-f filter] [ether]: the frames on an Ethernet
 * (/net/ether0, if it's not said), sent and received, as text, a line each
 * (snoopy(8)). A filter is a protocol's name (arp, ip, icmp, udp, tcp), or
 * an address or port: only frames that are, or have, it. -x adds the bytes,
 * -p takes frames meant for other machines too, -q leaves out the time.
 */

enum {
	Maxframe = 1600,
	Ehdr	= 14,
};

static int quiet, hex;
static char *filter;
static int matched;
static char out[1024];
static int nout;

static void
usage(void)
{
	fprint(2, "usage: snoopy [-pqx] [-n count] [-f filter] [ether]\n");
	exits("usage");
}

static void
say(char *s)
{
	nout += snprint(out + nout, sizeof out - nout, "%s%s", nout > 0 ? " " : "", s);
}

static void
match(char *s)
{
	if(filter != nil && strcmp(filter, s) == 0)
		matched = 1;
}

/* name value, which a filter may be */
static void
num(char *name, u32 v)
{
	char b[64], n[16];

	snprint(n, sizeof n, "%u", v);
	snprint(b, sizeof b, "%s %u", name, v);
	say(b);
}

static char*
ea(uchar *p, char *b)
{
	snprint(b, 16, "%02x%02x%02x%02x%02x%02x", p[0], p[1], p[2], p[3], p[4], p[5]);
	return b;
}

static void
ends(u32 src, int sport, u32 dst, int dport)
{
	char a[Ipaddrlen], b[Ipaddrlen], s[96], n[16];

	ipfmt(src, a);
	ipfmt(dst, b);
	match(a);
	match(b);
	if(sport < 0){
		snprint(s, sizeof s, "%s > %s", a, b);
	}else{
		snprint(s, sizeof s, "%s!%d > %s!%d", a, sport, b, dport);
		snprint(n, sizeof n, "%d", sport);
		match(n);
		snprint(n, sizeof n, "%d", dport);
		match(n);
	}
	say(s);
}

static void
arp(uchar *p, int n)
{
	char a[Ipaddrlen], b[Ipaddrlen], e[16], s[96];

	match("arp");
	say("arp");
	if(n < 28)
		return;
	ipfmt(nhgetl(p+14), a);
	ipfmt(nhgetl(p+24), b);
	match(a);
	match(b);
	if(nhgets(p+6) == 1)
		snprint(s, sizeof s, "who is %s? tell %s", b, a);
	else
		snprint(s, sizeof s, "%s is %s", a, ea(p+8, e));
	say(s);
}

static void
icmp(u32 src, u32 dst, uchar *p, int n)
{
	static char *types[] = {[0] = "echo reply", [3] = "unreachable", [8] = "echo request", [11] = "time exceeded"};

	match("icmp");
	say("icmp");
	ends(src, -1, dst, -1);
	if(n < 8)
		return;
	if(p[0] < nelem(types) && types[p[0]] != nil)
		say(types[p[0]]);
	else
		num("type", p[0]);
	if(p[0] == 3)
		num("code", p[1]);
	if(p[0] == 0 || p[0] == 8)
		num("seq", nhgets(p+6));
	num("len", n);
}

static void
udp(u32 src, u32 dst, uchar *p, int n)
{
	match("udp");
	say("udp");
	if(n < 8)
		return;
	ends(src, nhgets(p), dst, nhgets(p+2));
	num("len", n - 8);
}

static void
tcp(u32 src, u32 dst, uchar *p, int n)
{
	static char names[] = "FSRPAU";
	char f[8];
	int i, k, hl;

	match("tcp");
	say("tcp");
	if(n < 20 || (hl = (p[12]>>4)*4) < 20 || hl > n)
		return;
	ends(src, nhgets(p), dst, nhgets(p+2));
	k = 0;
	for(i = 0; i < 6; i++)
		if(p[13] & 1<<i)
			f[k++] = names[i];
	f[k] = 0;
	say(f);
	num("seq", nhgetl(p+4));
	if(p[13] & 0x10)
		num("ack", nhgetl(p+8));
	num("win", nhgets(p+14));
	num("len", n - hl);
}

static void
ip(uchar *p, int n)
{
	u32 src, dst;
	int hl, len;

	match("ip");
	if(n < 20 || p[0]>>4 != 4 || (hl = (p[0] & 0xf)*4) < 20 || (len = nhgets(p+2)) < hl || len > n){
		say("ip, damaged");
		return;
	}
	src = nhgetl(p+12);
	dst = nhgetl(p+16);
	n = len - hl;
	if(nhgets(p+6) & 0x1fff){
		say("ip");
		ends(src, -1, dst, -1);
		num("fragment at", (nhgets(p+6) & 0x1fff)*8);
		num("len", n);
		return;
	}
	switch(p[9]){
	case 1:
		icmp(src, dst, p+hl, n);
		break;
	case 6:
		tcp(src, dst, p+hl, n);
		break;
	case 17:
		udp(src, dst, p+hl, n);
		break;
	default:
		say("ip");
		ends(src, -1, dst, -1);
		num("protocol", p[9]);
		num("len", n);
	}
	if(nhgets(p+6) & 0x2000)
		say("and more fragments");
}

static void
dump(uchar *p, int n)
{
	int i;

	for(i = 0; i < n; i++)
		print("%s%02x%s", i%16 == 0 ? "\t" : " ", p[i], i%16 == 15 || i == n-1 ? "\n" : "");
}

/* the frame: 1 if it's one that's wanted */
static int
frame(uchar *p, int n, vlong t)
{
	char b[48], x[16], y[16];
	int type;

	nout = 0;
	out[0] = 0;
	matched = filter == nil;
	if(!quiet){
		snprint(b, sizeof b, "%lld.%06lld", t/1000000000, t/1000%1000000);
		say(b);
	}
	if(n < Ehdr)
		return 0;
	type = nhgets(p+12);
	switch(type){
	case 0x806:
		arp(p+Ehdr, n-Ehdr);
		break;
	case 0x800:
		ip(p+Ehdr, n-Ehdr);
		break;
	default:
		snprint(b, sizeof b, "ether %s > %s type %x", ea(p+6, x), ea(p, y), type);
		say(b);
		num("len", n);
	}
	if(!matched)
		return 0;
	print("%s\n", out);
	if(hex)
		dump(p, n);
	return 1;
}

void
main(int argc, char **argv)
{
	static uchar buf[Maxframe];
	char name[128], num[16], *ether;
	int cfd, fd, n, count, prom;

	argv0 = "snoopy";
	count = -1;
	prom = 0;
	ARGBEGIN{
	case 'n':
		count = atoi(EARGF(usage()));
		break;
	case 'f':
		filter = EARGF(usage());
		break;
	case 'p':
		prom = 1;
		break;
	case 'q':
		quiet = 1;
		break;
	case 'x':
		hex = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc > 1)
		usage();
	ether = argc == 1 ? argv[0] : "/net/ether0";
	snprint(name, sizeof name, "%s/clone", ether);
	if((cfd = open(name, ORDWR)) < 0)
		sysfatal("%s: %r", name);
	if((n = read(cfd, num, sizeof num - 1)) <= 0)
		sysfatal("%s: %r", name);
	num[n] = 0;
	if(fprint(cfd, "connect -1") < 0 || (prom && fprint(cfd, "promiscuous") < 0))
		sysfatal("%s: %r", name);
	snprint(name, sizeof name, "%s/%s/data", ether, num);
	if((fd = open(name, OREAD)) < 0)
		sysfatal("%s: %r", name);
	while(count != 0 && (n = read(fd, buf, sizeof buf)) > 0)
		if(frame(buf, n, nsec()) && count > 0)
			count--;
	exits(nil);
}
