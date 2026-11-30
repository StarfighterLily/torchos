#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "net.h"
#include "ip.h"

/*
 * ARP (RFC 826): which machine on an Ethernet has an address. A packet for
 * one not known waits while it's asked for, once a second, Tries times;
 * what's known is asked for again after Fresh, used meanwhile, and
 * forgotten if that isn't answered. An entry added by hand stays.
 */

enum {
	Narp	= 256,
	Maxheld	= 8,		/* packets waiting for an answer, an entry */
	Tries	= 4,
	Retryms	= 1000,
	Freshms	= 5*60*1000,

	Arplen	= 28,
	Hwether	= 1,
	Oprequest = 1,
	Opreply	= 2,

	/* state */
	Afree	= 0,
	Await,			/* asked for, not known */
	Aok,
	Astatic,
};

typedef struct Arpent Arpent;
struct Arpent {
	int	state;
	u32	ip;
	uchar	ea[Eaddrlen];
	Ipifc	*ifc;
	u64	when;		/* it was last heard from, or used if never */
	u64	due;		/* to be asked for again, if it's being asked for; or 0 */
	int	tries;
	Bqueue	wait;
};

static Arpent arps[Narp];
static uchar etherbcast[Eaddrlen] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

static void
etherhdr(Block *b, uchar *dst, Ether *e, int type)
{
	uchar *p;

	p = blockpush(b, Etherhdr);
	memmove(p, dst, Eaddrlen);
	memmove(p + Eaddrlen, e->ea, Eaddrlen);
	hnputs(p + 2*Eaddrlen, type);
}

static void
arppacket(Ipifc *f, int op, uchar *dst, u32 spa, uchar *tha, u32 tpa)
{
	Block *b;
	uchar *p;

	if((b = blockalloc(Arplen)) == nil)
		return;
	p = b->wp;
	hnputs(p, Hwether);
	hnputs(p+2, ETip);
	p[4] = Eaddrlen;
	p[5] = 4;
	hnputs(p+6, op);
	memmove(p+8, f->ether->ea, Eaddrlen);
	hnputl(p+14, spa);
	if(tha != nil)
		memmove(p+18, tha, Eaddrlen);
	else
		memset(p+18, 0, Eaddrlen);
	hnputl(p+24, tpa);
	b->wp += Arplen;
	etherhdr(b, dst, f->ether, ETarp);
	etheroq(f->ether, b);
}

static void
ask(Arpent *a, u64 now)
{
	arppacket(a->ifc, Oprequest, etherbcast, ifcsrc(a->ifc, a->ip), nil, a->ip);
	a->tries++;
	a->due = now + Retryms;
	ipwake(a->due);
}

static void
drop(Arpent *a)
{
	bqflush(&a->wait);
	memset(a, 0, sizeof *a);
}

static Arpent*
find(Ipifc *f, u32 ip)
{
	Arpent *a;

	for(a = arps; a < arps + Narp; a++)
		if(a->state != Afree && a->ip == ip && a->ifc == f)
			return a;
	return nil;
}

/* a new entry, the one longest silent giving way if there's no room; nil if all were added by hand */
static Arpent*
new(Ipifc *f, u32 ip, u64 now)
{
	Arpent *a, *old;

	old = nil;
	for(a = arps; a < arps + Narp; a++){
		if(a->state == Afree)
			break;
		if(a->state != Astatic && (old == nil || a->when < old->when))
			old = a;
	}
	if(a == arps + Narp){
		if(old == nil)
			return nil;
		a = old;
		drop(a);
	}
	a->state = Await;
	a->ip = ip;
	a->ifc = f;
	a->when = now;
	a->wait.max = Maxheld;
	return a;
}

static void
sendto(Arpent *a, Block *b)
{
	etherhdr(b, a->ea, a->ifc->ether, ETip);
	etheroq(a->ifc->ether, b);
}

void
arpsend(Ipifc *f, u32 next, Block *b)
{
	Arpent *a;
	u64 now;

	if(next == Ipbcast || ipselfbcast(next)){
		etherhdr(b, etherbcast, f->ether, ETip);
		etheroq(f->ether, b);
		return;
	}
	now = ipnow();
	a = find(f, next);
	if(a == nil && (a = new(f, next, now)) == nil){
		blockfree(b);
		return;
	}
	if(a->state == Await){
		bqput(&a->wait, b);
		if(a->due == 0)
			ask(a, now);
		return;
	}
	if(a->state == Aok && now - a->when > Freshms && a->due == 0){
		a->tries = 0;
		ask(a, now);
	}
	sendto(a, b);
}

/* ip is at ea, it's been heard */
static void
heard(Arpent *a, uchar *ea, u64 now)
{
	Block *b;

	if(a->state == Astatic)
		return;
	memmove(a->ea, ea, Eaddrlen);
	a->state = Aok;
	a->when = now;
	a->due = 0;
	a->tries = 0;
	while((b = bqget(&a->wait)) != nil)
		sendto(a, b);
}

void
arpin(void *v, Block *b)
{
	static u64 said;
	char s[Addrlen];
	Arpent *a;
	uchar *p;
	Ipifc *f;
	u32 spa, tpa, next;
	u64 now;
	int i, ours;

	p = b->rp + Etherhdr;
	qlock(&iplock);
	f = etherifc(v);
	if(f == nil || BLEN(b) < Etherhdr + Arplen || nhgets(p) != Hwether || nhgets(p+2) != ETip ||
	   p[4] != Eaddrlen || p[5] != 4 || (p[8] & 1))
		goto out;
	spa = nhgetl(p+14);
	tpa = nhgetl(p+24);
	now = ipnow();
	ours = 0;
	for(i = 0; i < f->na; i++){
		if(f->a[i].addr == tpa)
			ours = 1;
		if(f->a[i].addr == spa && memcmp(p+8, f->ether->ea, Eaddrlen) != 0){
			if(now - said > 10000 || said == 0)
				print("torch: %s: %02x%02x%02x%02x%02x%02x says it's %s too\n", f->ether->name,
					p[8], p[9], p[10], p[11], p[12], p[13], ipstr(spa, s));
			said = now;
			goto out;
		}
	}
	/* what's known is brought up to date by any of it; who speaks to us is worth knowing (RFC 826) */
	if(spa != 0 && !IPMULTI(spa) && spa != Ipbcast){
		a = find(f, spa);
		if(a == nil && ours && nhgets(p+6) == Oprequest && iproute(spa, &next) == f)
			a = new(f, spa, now);
		if(a != nil)
			heard(a, p+8, now);
	}
	if(ours && nhgets(p+6) == Oprequest)
		arppacket(f, Opreply, p+8, tpa, p+8, spa);
out:
	qunlock(&iplock);
	blockfree(b);
}

void
arpannounce(Ipifc *f, u32 addr)
{
	arppacket(f, Oprequest, etherbcast, addr, nil, addr);
}

void
arpforget(Ipifc *f)
{
	Arpent *a;

	for(a = arps; a < arps + Narp; a++)
		if(a->state != Afree && (f == nil || a->ifc == f))
			drop(a);
}

u64
arptimer(u64 now)
{
	Arpent *a;
	u64 due;

	due = 0;
	for(a = arps; a < arps + Narp; a++){
		if(a->state == Afree || a->due == 0)
			continue;
		if(a->due <= now){
			if(a->tries >= Tries){
				drop(a);
				continue;
			}
			ask(a, now);
		}
		if(due == 0 || a->due < due)
			due = a->due;
	}
	return due;
}

int
arpread(char *buf, int n)
{
	char s[Addrlen];
	Arpent *a;
	uchar *p;
	int k;

	k = 0;
	for(a = arps; a < arps + Narp && k < n; a++){
		p = a->ea;
		if(a->state == Await)
			k += snprint(buf+k, n-k, "# %s - %s wait\n", ipstr(a->ip, s), a->ifc->ether->name);
		else if(a->state != Afree)
			k += snprint(buf+k, n-k, "%s%s %02x%02x%02x%02x%02x%02x %s%s\n", a->state == Astatic ? "add " : "# ",
				ipstr(a->ip, s), p[0], p[1], p[2], p[3], p[4], p[5], a->ifc->ether->name, a->state == Astatic ? "" : " ok");
	}
	return k;
}

static void
parseea(char *s, uchar *ea)
{
	int i, d;

	for(i = 0; i < 2*Eaddrlen; i++){
		d = s[i] >= '0' && s[i] <= '9' ? s[i] - '0' : s[i] >= 'a' && s[i] <= 'f' ? s[i] - 'a' + 10 : -1;
		if(d < 0)
			errorf("bad Ethernet address: %s", s);
		ea[i/2] = ea[i/2]<<4 | d;
	}
	if(s[i] != 0)
		errorf("bad Ethernet address: %s", s);
}

void
arpctl(int nf, char **f, char *line)
{
	uchar ea[Eaddrlen];
	Arpent *a;
	Ipifc *ifc;
	u32 ip, next;

	if(nf == 1 && strcmp(f[0], "flush") == 0){
		arpforget(nil);
		return;
	}
	if(nf >= 2 && nf <= 4 && (strcmp(f[0], "add") == 0 || strcmp(f[0], "del") == 0)){
		ip = parseaddr(f[1]);
		ifc = iproute(ip, &next);
		if(ifc == nil || ifc->ether == nil || next != ip)
			errorf("%s isn't on an Ethernet of ours", f[1]);
		a = find(ifc, ip);
		if(strcmp(f[0], "del") == 0){
			if(a == nil)
				errorf("%s isn't known", f[1]);
			drop(a);
			return;
		}
		if(nf == 2)
			error("add address ether");
		parseea(f[2], ea);
		if(a == nil && (a = new(ifc, ip, ipnow())) == nil)
			errorf("%d entries already", Narp);
		heard(a, ea, ipnow());
		memmove(a->ea, ea, Eaddrlen);
		a->state = Astatic;
		return;
	}
	errorf("unknown control message: %s", line);
}
