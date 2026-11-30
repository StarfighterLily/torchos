#include <u.h>
#include <libc.h>
#include <ip.h>

/*
 * DHCP's messages (RFC 2131, 2132): one made, and one taken apart, which
 * may be anything at all.
 */

enum {
	/* where things are in it (RFC 2131, 2) */
	Op	= 0,
	Htype	= 1,
	Hlen	= 2,
	Xid	= 4,
	Flags	= 10,
	Ciaddr	= 12,
	Yiaddr	= 16,
	Chaddr	= 28,
	Magic	= 236,
	Options	= 240,
	Bootrequest = 1,
	Bootreply = 2,
	Fbroadcast = 0x8000,
	Maxmsg	= 576,		/* what we'll take, with its IP header */

	/* options (RFC 2132) */
	Opad	= 0,
	Omask	= 1,
	Orouter	= 3,
	Odns	= 6,
	Ohost	= 12,
	Odomain	= 15,
	Ontp	= 42,
	Oaddr	= 50,
	Olease	= 51,
	Otype	= 53,
	Oserver	= 54,
	Oparams	= 55,
	Omaxmsg	= 57,
	Oclient	= 61,
	Oend	= 255,
};

static uchar Magiccookie[] = {99, 130, 83, 99};

static uchar*
putopt(uchar *p, int opt, int n, void *v)
{
	*p++ = opt;
	*p++ = n;
	memmove(p, v, n);
	return p + n;
}

static uchar*
putaddr(uchar *p, int opt, u32 a)
{
	uchar b[4];

	hnputl(b, a);
	return putopt(p, opt, 4, b);
}

void
dhcpbuild(uchar *m, uchar *ea, int type, u32 xid, u32 ciaddr, u32 addr, u32 server)
{
	static uchar params[] = {Omask, Orouter, Odns, Ohost, Odomain, Ontp, Olease};
	uchar *p, id[1+Etheraddrlen], b;

	memset(m, 0, Dhcplen);
	m[Op] = Bootrequest;
	m[Htype] = 1;
	m[Hlen] = Etheraddrlen;
	hnputl(m + Xid, xid);
	hnputs(m + Flags, Fbroadcast);
	hnputl(m + Ciaddr, ciaddr);
	memmove(m + Chaddr, ea, Etheraddrlen);
	memmove(m + Magic, Magiccookie, 4);
	p = m + Options;
	b = type;
	p = putopt(p, Otype, 1, &b);
	id[0] = 1;
	memmove(id+1, ea, Etheraddrlen);
	p = putopt(p, Oclient, sizeof id, id);
	if(addr != 0)
		p = putaddr(p, Oaddr, addr);
	if(server != 0)
		p = putaddr(p, Oserver, server);
	hnputs(id, Maxmsg);
	p = putopt(p, Omaxmsg, 2, id);
	p = putopt(p, Oparams, sizeof params, params);
	*p = Oend;
}

/* a string option, with nothing in it that would break a line of ndb */
static void
getstr(char *buf, int nbuf, uchar *p, int n)
{
	int i, k;

	k = 0;
	for(i = 0; i < n && k < nbuf-1; i++)
		if(p[i] > ' ' && p[i] < 0x7f && strchr("\"#=", p[i]) == nil)
			buf[k++] = p[i];
	buf[k] = 0;
}

int
dhcpparse(uchar *m, int n, uchar *ea, u32 xid, Dhcp *c)
{
	uchar *p, *e;
	int opt, len, i;

	if(n < Options || m[Op] != Bootreply || nhgetl(m + Xid) != xid || memcmp(m + Chaddr, ea, Etheraddrlen) != 0 ||
	   memcmp(m + Magic, Magiccookie, 4) != 0)
		return -1;
	memset(c, 0, sizeof *c);
	c->addr = nhgetl(m + Yiaddr);
	e = m + n;
	for(p = m + Options; p < e && *p != Oend; p += len){
		opt = *p++;
		len = 0;
		if(opt == Opad)
			continue;
		if(p >= e)
			break;
		len = *p++;
		if(len > e - p)
			break;
		switch(opt){
		case Otype:
			if(len >= 1)
				c->type = p[0];
			break;
		case Ohost:
			getstr(c->host, sizeof c->host, p, len);
			break;
		case Odomain:
			getstr(c->domain, sizeof c->domain, p, len);
			break;
		}
		if(len < 4)
			continue;
		switch(opt){
		case Omask:
			c->mask = nhgetl(p);
			break;
		case Orouter:
			c->gw = nhgetl(p);
			break;
		case Odns:
			for(i = 0; i+4 <= len && c->ndns < Dhcpmaxdns; i += 4)
				c->dns[c->ndns++] = nhgetl(p+i);
			break;
		case Ontp:
			c->ntp = nhgetl(p);
			break;
		case Olease:
			c->lease = nhgetl(p);
			break;
		case Oserver:
			c->server = nhgetl(p);
			break;
		}
	}
	if(c->mask == 0 || maskbits(c->mask) < 0)
		c->mask = classmask(c->addr);
	return 0;
}
