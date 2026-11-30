#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "net.h"
#include "ip.h"

/*
 * Interfaces (/net/ipifc) and routes (/net/iproute). An interface is bound
 * to an Ethernet or is the loopback, which there's always one of; each
 * address it's given adds a route to that address's network through it,
 * whose gateway is the address itself, and says who we are there. A packet
 * goes by the route with the longest mask that holds its address.
 */

typedef struct Route Route;
struct Route {
	u32	dst, mask;
	u32	gate;
	Ipifc	*ifc;		/* a network we're on: the gate is our address there. nil: through a gateway */
};

static Route routes[Nroute];
static int nroute;

static Ipifc*
nthifc(int i)
{
	Conv *c;

	c = ipifcproto.conv[i];
	return c != nil && c->ifc != nil && c->ifc->bound ? c->ifc : nil;
}

Ipifc*
etherifc(Ether *e)
{
	Ipifc *f;
	int i;

	for(i = 0; i < ipifcproto.nconv; i++)
		if((f = nthifc(i)) != nil && f->ether == e && e != nil)
			return f;
	return nil;
}

int
ipself(u32 a)
{
	Ipifc *f;
	int i, j;

	if(IPLOOP(a))
		return 1;
	for(i = 0; i < ipifcproto.nconv; i++)
		if((f = nthifc(i)) != nil)
			for(j = 0; j < f->na; j++)
				if(f->a[j].addr == a)
					return 1;
	return 0;
}

int
ipselfbcast(u32 a)
{
	Ipifc *f;
	int i, j;

	if(a == Ipbcast)
		return 1;
	for(i = 0; i < ipifcproto.nconv; i++)
		if((f = nthifc(i)) != nil && f->ether != nil)
			for(j = 0; j < f->na; j++)
				if(maskbits(f->a[j].mask) < 31 && (f->a[j].addr | ~f->a[j].mask) == a)
					return 1;
	return 0;
}

/* the longest that holds a, or nil */
static Route*
lookup(u32 a)
{
	Route *r, *best;

	best = nil;
	for(r = routes; r < routes + nroute; r++)
		if((a & r->mask) == r->dst && (best == nil || r->mask > best->mask))
			best = r;
	return best;
}

Ipifc*
iproute(u32 dst, u32 *next)
{
	Route *r;
	Ipifc *f;
	int i;

	if(dst == Ipbcast){
		/* every machine on the wire: the first we have */
		for(i = 0; i < ipifcproto.nconv; i++)
			if((f = nthifc(i)) != nil && f->ether != nil){
				*next = dst;
				return f;
			}
		return nil;
	}
	if((r = lookup(dst)) == nil)
		return nil;
	*next = dst;
	if(r->ifc == nil){
		*next = r->gate;
		r = lookup(r->gate);	/* which must be on a network of ours: no gateway is behind another */
		if(r == nil || r->ifc == nil)
			return nil;
	}
	return r->ifc;
}

u32
ifcsrc(Ipifc *f, u32 dst)
{
	int i;

	for(i = 0; i < f->na; i++)
		if((f->a[i].addr & f->a[i].mask) == (dst & f->a[i].mask))
			return f->a[i].addr;
	return f->na > 0 ? f->a[0].addr : 0;
}

u32
ipsrc(u32 dst)
{
	Ipifc *f;
	u32 next;

	if(ipself(dst))
		return dst;
	f = iproute(dst, &next);
	return f != nil ? ifcsrc(f, next) : 0;
}

static Route*
findroute(u32 dst, u32 mask, u32 gate)
{
	Route *r;

	for(r = routes; r < routes + nroute; r++)
		if(r->dst == dst && r->mask == mask && r->gate == gate)
			return r;
	return nil;
}

static void
addroute(u32 dst, u32 mask, u32 gate, Ipifc *f)
{
	Route *r;

	if(findroute(dst, mask, gate) != nil)
		return;
	if(nroute == Nroute)
		errorf("%d routes already", Nroute);
	r = &routes[nroute++];
	r->dst = dst;
	r->mask = mask;
	r->gate = gate;
	r->ifc = f;
}

static void
delroute(Route *r)
{
	nroute--;
	memmove(r, r+1, (routes + nroute - r) * sizeof *r);
}

/* those through f: and, by a gateway, those that had need of them */
static void
ifcroutes(Ipifc *f, u32 gate)
{
	Route *r;

	for(r = routes; r < routes + nroute; )
		if(r->ifc == f && (gate == 0 || r->gate == gate))
			delroute(r);
		else
			r++;
	for(r = routes; r < routes + nroute; )
		if(r->ifc == nil && (lookup(r->gate) == nil || lookup(r->gate)->ifc == nil))
			delroute(r);
		else
			r++;
}

int
routeread(char *buf, int n)
{
	char d[Addrlen], mask[Addrlen], g[Addrlen];
	Route *r;
	int k;

	k = 0;
	for(r = routes; r < routes + nroute && k < n; r++)
		k += snprint(buf+k, n-k, "add %s %s %s\n", ipstr(r->dst, d), ipstr(r->mask, mask), ipstr(r->gate, g));
	return k;
}

/* iproute's commands */
void
routectl(int nf, char **f, char *line)
{
	u32 dst, mask, gate;
	Route *r;

	if(nf == 4 && strcmp(f[0], "add") == 0){
		dst = parseaddr(f[1]);
		mask = parsemask(f[2]);
		gate = parseaddr(f[3]);
		if(dst & ~mask)
			errorf("%s isn't a network of mask %s", f[1], f[2]);
		if(findroute(dst, mask, gate) != nil)
			return;
		if(ipself(gate))
			errorf("%s is this machine", f[3]);
		r = lookup(gate);
		if(r == nil || r->ifc == nil)
			errorf("no way to the gateway %s", f[3]);
		addroute(dst, mask, gate, nil);
	}else if((nf == 3 || nf == 4) && strcmp(f[0], "remove") == 0){
		dst = parseaddr(f[1]);
		mask = parsemask(f[2]);
		gate = nf == 4 ? parseaddr(f[3]) : 0;
		for(r = routes; r < routes + nroute; r++)
			if(r->dst == dst && r->mask == mask && (nf == 3 || r->gate == gate)){
				if(r->ifc != nil)
					error("that network's route goes with its interface's address");
				delroute(r);
				return;
			}
		error("no such route");
	}else if(nf == 1 && strcmp(f[0], "flush") == 0){
		for(r = routes; r < routes + nroute; )
			if(r->ifc == nil)
				delroute(r);
			else
				r++;
	}else
		errorf("unknown control message: %s", line);
}

int
selfread(char *buf, int n)
{
	char a[Addrlen];
	Ipifc *f;
	int i, j, k;

	k = 0;
	for(i = 0; i < ipifcproto.nconv; i++)
		if((f = nthifc(i)) != nil)
			for(j = 0; j < f->na && k < n; j++)
				k += snprint(buf+k, n-k, "%s %d\n", ipstr(f->a[j].addr, a), f->x);
	return k;
}

/* the interface stops being one of anything */
static void
unbind(Ipifc *f)
{
	if(!f->bound)
		return;
	if(f->ether != nil){
		etherkuse(f->ether, ETip, nil, nil);
		etherkuse(f->ether, ETarp, nil, nil);
		arpforget(f);
	}
	ifcroutes(f, 0);
	f->na = 0;
	f->bound = 0;
	f->ether = nil;
	f->dev[0] = 0;
}

/* what is "ether", with its Ether and the name it was found by, or "loopback" */
void
ifcbind(Conv *c, char *what, char *dev, Ether *e)
{
	Ipifc *f;

	f = c->ifc;
	if(f->bound){
		/* as a replayed ctl says it */
		if(f->ether == e && (e == nil || strcmp(f->dev, dev) == 0))
			return;
		error("already bound");
	}
	if(strcmp(what, "loopback") == 0){
		f->bound = 1;
		f->mtu = Loopmtu;
		return;
	}
	if(etherifc(e) != nil)
		errorf("%s is bound to another interface", e->name);
	/* its ctl is to read as what was written */
	if(strlen(dev) >= sizeof f->dev || strchr(dev, ' ') != nil || strchr(dev, '\t') != nil || strchr(dev, '\'') != nil)
		error("too odd a name to bind by");
	if(etherkuse(e, ETip, ipetherin, e) < 0 || etherkuse(e, ETarp, arpin, e) < 0){
		etherkuse(e, ETip, nil, nil);
		errorf("%s has no room for another user", e->name);
	}
	f->bound = 1;
	f->ether = e;
	f->mtu = Ethermtu;
	kstrcpy(f->dev, dev, sizeof f->dev);
}

static void
addaddr(Ipifc *f, u32 addr, u32 mask)
{
	int i;

	for(i = 0; i < f->na; i++)
		if(f->a[i].addr == addr){
			if(f->a[i].mask == mask)
				return;
			error("that address is there with another mask");
		}
	if(addr == 0 || addr == Ipbcast || IPMULTI(addr) || ((addr & ~mask) == 0 && maskbits(mask) < 31) ||
	   ((addr | mask) == 0xffffffffU && maskbits(mask) < 31))
		error("that's no machine's address");
	if(IPLOOP(addr) != (f->ether == nil))
		error(f->ether == nil ? "the loopback's addresses are 127's" : "127's addresses are the loopback's");
	if(ipself(addr) && !IPLOOP(addr))
		error("another interface has that address");
	if(f->na == Nifaddr)
		errorf("%d addresses already", Nifaddr);
	addroute(addr & mask, mask, addr, f);
	f->a[f->na].addr = addr;
	f->a[f->na].mask = mask;
	f->na++;
	if(f->ether != nil)
		arpannounce(f, addr);
}

static void
deladdr(Ipifc *f, u32 addr)
{
	int i;

	for(i = 0; i < f->na; i++)
		if(f->a[i].addr == addr){
			f->na--;
			memmove(&f->a[i], &f->a[i+1], (f->na - i) * sizeof f->a[0]);
			ifcroutes(f, addr);
			return;
		}
	error("the interface hasn't that address");
}

static int
ifccreate(Conv *c)
{
	c->ifc = malloc(sizeof *c->ifc);
	if(c->ifc == nil)
		return -1;
	c->ifc->x = c->x;
	return 0;
}

static int
ifcdone(Conv *c)
{
	return !c->ifc->bound;	/* one that's bound stays, whoever has it open */
}

static void
ifcdestroy(Conv *c)
{
	free(c->ifc);
}

/* (bind is devip.c's, which has to look the Ethernet up first) */
static int
ifcctl(Conv *c, int nf, char **w)
{
	Ipifc *f;

	f = c->ifc;
	if(nf == 1 && strcmp(w[0], "unbind") == 0){
		if(f->x == 0)
			error("the loopback stays");
		unbind(f);
		return 0;
	}
	if(strcmp(w[0], "add") != 0 && strcmp(w[0], "remove") != 0 && strcmp(w[0], "mtu") != 0)
		return -1;
	if(!f->bound)
		error("the interface isn't bound");
	if(nf == 3 && strcmp(w[0], "add") == 0)
		addaddr(f, parseaddr(w[1]), parsemask(w[2]));
	else if((nf == 2 || nf == 3) && strcmp(w[0], "remove") == 0)
		deladdr(f, parseaddr(w[1]));
	else if(nf == 2 && strcmp(w[0], "mtu") == 0){
		f->mtu = parsenum(w[1], 576, f->ether != nil ? Ethermtu : Loopmtu);
		tcpmtu();
	}else
		return -1;
	return 0;
}

static int
ifcctlstate(Conv *c, char *buf, int n)
{
	char a[Addrlen], mask[Addrlen];
	Ipifc *f;
	int i, k;

	f = c->ifc;
	if(!f->bound)
		return 0;
	if(f->ether != nil)
		k = snprint(buf, n, "bind ether %s\n", f->dev);
	else
		k = snprint(buf, n, "bind loopback\n");
	for(i = 0; i < f->na; i++)
		k += snprint(buf+k, n-k, "add %s %s\n", ipstr(f->a[i].addr, a), ipstr(f->a[i].mask, mask));
	return k + snprint(buf+k, n-k, "mtu %d\n", f->mtu);
}

static int
ifcstatus(Conv *c, char *buf, int n)
{
	char a[Addrlen];
	Ipifc *f;
	int i, k;

	f = c->ifc;
	if(!f->bound)
		return snprint(buf, n, "unbound\n");
	k = snprint(buf, n, "%s", f->ether != nil ? f->ether->name : "loopback");
	for(i = 0; i < f->na; i++)
		k += snprint(buf+k, n-k, " %s/%d", ipstr(f->a[i].addr, a), maskbits(f->a[i].mask));
	return k + snprint(buf+k, n-k, " mtu %d in %llu out %llu errors %llu %llu\n", f->mtu, f->in, f->out, f->inerr, f->outerr);
}

static int
ifcstats(char *buf, int n)
{
	return ipstats(buf, n);
}

Proto ipifcproto = {
	.name = "ipifc",
	.num = -1,
	.help = "bind ether path\nbind loopback\nunbind\nadd address mask\nremove address\nmtu N\n",
	.create = ifccreate,
	.done = ifcdone,
	.destroy = ifcdestroy,
	.status = ifcstatus,
	.ctlstate = ifcctlstate,
	.ctl = ifcctl,
	.stats = ifcstats,
};

/* at boot: the loopback, interface 0 */
void
ipifcinit(void)
{
	Conv *c;

	if(waserror()){
		print("torch: ip: no loopback: %s\n", up->errstr);
		return;
	}
	c = newconv(&ipifcproto);
	ifcbind(c, "loopback", nil, nil);
	addaddr(c->ifc, 0x7f000001, 0xff000000);
	poperror();
}
