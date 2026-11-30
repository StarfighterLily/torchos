#include <u.h>
#include <libc.h>
#include <ip.h>

/*
 * ipconfig: give an Ethernet an address (docs/network.md, "Configuring";
 * ipconfig(8)).
 *
 *	ipconfig [-d] [ether]			by DHCP
 *	ipconfig -s address/bits [-g gateway] [ether]	this one
 *	ipconfig -u [ether]			none
 *	ipconfig -w				wait until there's one
 *
 * ether is /net/ether0 if not given. DHCP (RFC 2131, 2132) is spoken in
 * Ethernet frames through #l, so that nothing need be known of IP to speak
 * it: one interface has nothing to do with another. What's found goes to
 * /net/ipifc, /net/iproute and /net/ndb; then ipconfig returns, and a
 * process it leaves behind renews the lease, or gets another when it's
 * lost. With -d it says what it does.
 */

enum {
	/* Ethernet, IP and UDP headers */
	Ehdr	= 14,
	Ihdr	= 20,
	Uhdr	= 8,
	Hdrs	= Ehdr + Ihdr + Uhdr,
	ETip	= 0x800,
	Ptudp	= 17,
	Sport	= 67,
	Cport	= 68,

	Tries	= 5,
	Waitms	= 100,
	Waits	= 600,		/* a minute of them */
	Minlease = 60,		/* seconds: a server that says less is asked no more often */
};

static char *ether;
static uchar ea[Etheraddrlen];
static int debug;
static int efd = -1;		/* its frames of IP */
static Dhcp have;

static void
usage(void)
{
	fprint(2, "usage: ipconfig [-d] [-s address/bits [-g gateway]] [-uw] [ether]\n");
	exits("usage");
}

static void
onalarm(void *u, char *note)
{
	USED(u);
	noted(strcmp(note, "alarm") == 0 ? NCONT : NDFLT);
}

static int
openether(void)
{
	char name[128], num[16];
	int cfd, n, fd;

	snprint(name, sizeof name, "%s/clone", ether);
	if((cfd = open(name, ORDWR)) < 0)
		return -1;
	n = read(cfd, num, sizeof num - 1);
	if(n <= 0 || fprint(cfd, "connect %d", ETip) < 0){
		close(cfd);
		return -1;
	}
	num[n] = 0;
	snprint(name, sizeof name, "%s/%s/data", ether, num);
	fd = open(name, ORDWR);
	close(cfd);
	return fd;
}

/* a DHCP message, broadcast: of type, asking (if that's what it does) for addr of server; ciaddr if it's ours to renew */
static int
send(int type, u32 xid, u32 ciaddr, u32 addr, u32 server)
{
	uchar f[Hdrs + Dhcplen], *p;
	int n;

	memset(f, 0, sizeof f);
	n = Dhcplen;
	dhcpbuild(f + Hdrs, ea, type, xid, ciaddr, addr, server);
	p = f + Ehdr + Ihdr;
	hnputs(p, Cport);
	hnputs(p+2, Sport);
	hnputs(p+4, Uhdr + n);		/* no checksum: 0 says so */
	p = f + Ehdr;
	p[0] = 0x45;
	hnputs(p+2, Ihdr + Uhdr + n);
	p[8] = 64;
	p[9] = Ptudp;
	hnputl(p+12, ciaddr);
	hnputl(p+16, 0xffffffffU);
	hnputs(p+10, ipcksum(p, Ihdr, 0));
	memset(f, 0xff, Etheraddrlen);
	hnputs(f+12, ETip);
	n += Hdrs;
	return write(efd, f, n) == n ? 0 : -1;
}

/* wait ms for a message answering xid: its type, or -1 */
static int
recv(u32 xid, int ms, Dhcp *c)
{
	static uchar f[2048];
	vlong end;
	uchar *p;
	int n, hl;

	end = nsec() + ms*1000000LL;
	for(;;){
		ms = (end - nsec()) / 1000000;
		if(ms <= 0)
			return -1;
		alarm(ms);
		n = read(efd, f, sizeof f);
		alarm(0);
		if(n < 0)
			continue;		/* the alarm, most likely */
		if(n < Hdrs)
			continue;
		p = f + Ehdr;
		hl = (p[0] & 0xf) * 4;
		if(p[0]>>4 != 4 || hl < Ihdr || p[9] != Ptudp || ipcksum(p, hl, 0) != 0)
			continue;
		p += hl;
		if(p + Uhdr > f + n || nhgets(p+2) != Cport || nhgets(p) != Sport)
			continue;
		p += Uhdr;
		if(dhcpparse(p, f + n - p, ea, xid, c) == 0 && c->type != 0)
			return c->type;
	}
}

static u32
newxid(void)
{
	uchar b[4];
	int fd;

	if((fd = open("/dev/random", OREAD)) < 0 || read(fd, b, sizeof b) != sizeof b)
		hnputl(b, nsec() ^ getpid());
	if(fd >= 0)
		close(fd);
	return nhgetl(b);
}

/* ask for addr of server, or (server 0) to keep it: 1 if it's ours, 0 if it's refused, -1 if nobody answers */
static int
request(u32 xid, u32 addr, u32 server, int renew, Dhcp *c)
{
	int i, t;

	for(i = 0; i < Tries; i++){
		if(send(Dhcprequest, xid, renew ? addr : 0, renew ? 0 : addr, server) < 0)
			return -1;
		do
			t = recv(xid, 1000 << i, c);
		while(t == Dhcpoffer);
		if(t == Dhcpack && c->addr == addr)
			return 1;
		if(t == Dhcpnak)
			return 0;
	}
	return -1;
}

static int
dhcp(Dhcp *c)
{
	char s[Ipaddrlen];
	u32 xid;
	int i, t;

	for(i = 0; i < Tries; i++){
		xid = newxid();
		if(send(Dhcpdiscover, xid, 0, 0, 0) < 0)
			return -1;
		do
			t = recv(xid, 1000 << i, c);
		while(t > 0 && t != Dhcpoffer);
		if(t < 0)
			continue;
		if(debug)
			print("offered %s\n", ipfmt(c->addr, s));
		if(request(xid, c->addr, c->server, 0, c) == 1)
			return 0;
	}
	werrstr("no answer from a DHCP server");
	return -1;
}

static int
put(char *file, char *cmd)
{
	int fd, r;

	if((fd = open(file, OWRITE)) < 0)
		return -1;
	r = write(fd, cmd, strlen(cmd)) == (long)strlen(cmd) ? 0 : -1;
	close(fd);
	if(debug)
		print("%s: %s%s\n", file, cmd, r < 0 ? ": failed" : "");
	return r;
}

/* the ctl of the interface bound to ether, in buf; or -1 */
static int
findifc(char *buf, int nbuf)
{
	char name[64], ctl[1024], want[160];
	int dfd, fd, n, i;
	Dir *d;

	snprint(want, sizeof want, "bind ether %s\n", ether);
	if((dfd = open("/net/ipifc", OREAD)) < 0)
		return -1;
	n = dirread(dfd, &d);
	close(dfd);
	for(i = 0; i < n; i++){
		if(!(d[i].mode & DMDIR))
			continue;
		snprint(name, sizeof name, "/net/ipifc/%s/ctl", d[i].name);
		if((fd = open(name, OREAD)) < 0)
			continue;
		long k = read(fd, ctl, sizeof ctl - 1);
		close(fd);
		if(k <= 0)
			continue;
		ctl[k] = 0;
		if(strncmp(ctl, want, strlen(want)) == 0){
			snprint(buf, nbuf, "%s", name);
			free(d);
			return 0;
		}
	}
	if(n > 0)
		free(d);
	return -1;
}

/* an interface bound to ether, made if there's none: its ctl's name in buf */
static int
ifc(char *buf, int nbuf)
{
	char num[16];
	int fd, n;

	if(findifc(buf, nbuf) == 0)
		return 0;
	if((fd = open("/net/ipifc/clone", ORDWR)) < 0)
		return -1;
	n = read(fd, num, sizeof num - 1);
	if(n <= 0 || fprint(fd, "bind ether %s", ether) < 0){
		close(fd);
		return -1;
	}
	num[n] = 0;
	close(fd);		/* bound, it stays */
	snprint(buf, nbuf, "/net/ipifc/%s/ctl", num);
	return 0;
}

/* what ndb is to say of us: cs and dns read it, and whoever wants to know that the network's up */
static void
putndb(Dhcp *c)
{
	char buf[1024], a[Ipaddrlen], b[Ipaddrlen], g[Ipaddrlen];
	int n, i, fd;

	n = snprint(buf, sizeof buf, "ip=%s ipmask=%s", ipfmt(c->addr, a), ipfmt(c->mask, b));
	if(c->gw != 0)
		n += snprint(buf+n, sizeof buf - n, " ipgw=%s", ipfmt(c->gw, g));
	n += snprint(buf+n, sizeof buf - n, "\n");
	if(c->host[0])
		n += snprint(buf+n, sizeof buf - n, "\tsys=%s\n", c->host);
	if(c->domain[0])
		n += snprint(buf+n, sizeof buf - n, "\tdnsdomain=%s\n", c->domain);
	for(i = 0; i < c->ndns; i++)
		n += snprint(buf+n, sizeof buf - n, "\tdns=%s\n", ipfmt(c->dns[i], a));
	if(c->ntp != 0)
		n += snprint(buf+n, sizeof buf - n, "\tntp=%s\n", ipfmt(c->ntp, a));
	if((fd = open("/net/ndb", OWRITE|OTRUNC)) < 0)
		return;
	write(fd, buf, n);
	close(fd);
}

static int
take(Dhcp *c)
{
	char ctl[64], cmd[128], a[Ipaddrlen], b[Ipaddrlen];

	if(ifc(ctl, sizeof ctl) < 0)
		return -1;
	snprint(cmd, sizeof cmd, "add %s %s", ipfmt(c->addr, a), ipfmt(c->mask, b));
	if(put(ctl, cmd) < 0)
		return -1;
	if(c->gw != 0){
		snprint(cmd, sizeof cmd, "add 0.0.0.0 0.0.0.0 %s", ipfmt(c->gw, a));
		if(put("/net/iproute", cmd) < 0)
			fprint(2, "ipconfig: %s: %r\n", cmd);
	}
	putndb(c);
	return 0;
}

static void
drop(Dhcp *c)
{
	char ctl[64], cmd[64], a[Ipaddrlen];
	int fd;

	if(findifc(ctl, sizeof ctl) < 0)
		return;
	snprint(cmd, sizeof cmd, "remove %s", ipfmt(c->addr, a));
	put(ctl, cmd);
	if((fd = open("/net/ndb", OWRITE|OTRUNC)) >= 0)
		close(fd);
}

/* has the interface the address still? */
static int
stillours(void)
{
	char name[64], buf[1024], want[64], a[Ipaddrlen];
	int fd, n;

	if(findifc(name, sizeof name) < 0 || (fd = open(name, OREAD)) < 0)
		return 0;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	snprint(want, sizeof want, "add %s ", ipfmt(have.addr, a));
	return strstr(buf, want) != nil;
}

/* keep the lease, for as long as it's kept */
static void
keep(void)
{
	vlong got;
	Dhcp c;
	int r;

	for(;;){
		got = nsec();
		if(have.lease == 0xffffffffU)
			return;
		if(have.lease < Minlease)
			have.lease = Minlease;
		/* half of it, then again at each half of what's left (RFC 2131, 4.4.5) */
		r = -1;
		while(r < 0){
			vlong left = have.lease*1000000000LL - (nsec() - got);
			if(left <= 0)
				break;
			if(left > 10*1000000000LL)
				left /= 2;
			while(left > 0){
				long ms = left > 3600*1000000000LL ? 3600*1000 : left/1000000 + 1;
				sleep(ms);
				left -= ms*1000000LL;
			}
			if(!stillours())
				return;		/* somebody has given it another, or none */
			if((efd = openether()) < 0)
				continue;
			r = request(newxid(), have.addr, 0, 1, &c);
			close(efd);
		}
		if(r == 1){
			if(c.lease != 0)
				have.lease = c.lease;
			continue;
		}
		fprint(2, "ipconfig: %s: the lease has gone\n", ether);
		drop(&have);
		for(;;){
			if((efd = openether()) >= 0){
				r = dhcp(&c);
				close(efd);
				if(r == 0 && take(&c) == 0)
					break;
			}
			sleep(30*1000);
		}
		have = c;
	}
}

static void
fixed(char *addr, char *gw)
{
	char *p;
	int bits;

	if((p = strchr(addr, '/')) != nil)
		*p++ = 0;
	if(parseaddr(addr, &have.addr) < 0)
		sysfatal("bad address: %s", addr);
	have.mask = classmask(have.addr);
	if(p != nil){
		bits = atoi(p);
		if(bits < 1 || bits > 32)
			sysfatal("bad mask: /%s", p);
		have.mask = 0xffffffffU << (32-bits);
	}
	if(gw != nil && parseaddr(gw, &have.gw) < 0)
		sysfatal("bad address: %s", gw);
	if(take(&have) < 0)
		sysfatal("%s: %r", ether);
}

/* until an address has been given, by whoever does it: not for ever */
static void
waitnet(void)
{
	char c;
	int i, fd, n;

	for(i = 0; i < Waits; i++){
		if((fd = open("/net/ndb", OREAD)) < 0)
			sysfatal("/net/ndb: %r");
		n = read(fd, &c, 1);
		close(fd);
		if(n == 1)
			return;
		sleep(Waitms);
	}
	sysfatal("the network isn't up");
}

static void
undo(void)
{
	char ctl[64];
	int fd;

	if(findifc(ctl, sizeof ctl) < 0)
		sysfatal("%s has no interface", ether);
	if(put(ctl, "unbind") < 0)
		sysfatal("%r");
	if((fd = open("/net/ndb", OWRITE|OTRUNC)) >= 0)
		close(fd);
}

void
main(int argc, char **argv)
{
	char *addr, *gw;
	int un;

	argv0 = "ipconfig";
	addr = gw = nil;
	un = 0;
	ARGBEGIN{
	case 'd':
		debug = 1;
		break;
	case 's':
		addr = EARGF(usage());
		break;
	case 'g':
		gw = EARGF(usage());
		break;
	case 'u':
		un = 1;
		break;
	case 'w':
		waitnet();
		exits(nil);
	default:
		usage();
	}ARGEND
	if(argc > 1 || (gw != nil && addr == nil))
		usage();
	ether = argc == 1 ? argv[0] : "/net/ether0";
	if(myetheraddr(ea, ether) < 0)
		sysfatal("%s: %r", ether);
	if(un){
		undo();
		exits(nil);
	}
	if(addr != nil){
		fixed(addr, gw);
		exits(nil);
	}
	notify(onalarm);
	if((efd = openether()) < 0)
		sysfatal("%s: %r", ether);
	if(dhcp(&have) < 0)
		sysfatal("%s: %r", ether);
	close(efd);
	if(take(&have) < 0)
		sysfatal("%s: %r", ether);
	/* renewing is for a process nobody waits for, or interrupts */
	switch(rfork(RFPROC|RFFDG|RFNOTEG|RFNOWAIT)){
	case -1:
		sysfatal("rfork: %r");
	case 0:
		debug = 0;
		keep();
	}
	exits(nil);
}
