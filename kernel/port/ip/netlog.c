#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "net.h"
#include "ip.h"

/*
 * netlog=192.168.1.10!6666 on the command line (docs/bringup.md): each line
 * of kmesg, those from before there was a network first, is sent to that
 * address as a UDP datagram, for tools/netlog.py to print. It's how a
 * machine with no serial line is heard from.
 */

enum {
	Linemax	= 512,
	Everyms	= 100,
	Udphdr	= 8,
	Port	= 6666,
};

static u32 addr;
static u16 port;

/* a line: -1 if there's no way there yet */
static int
sendline(char *s, int n)
{
	Block *b;
	uchar *p;
	u32 src;
	int r;

	qlock(&iplock);
	src = ipsrc(addr);
	if(src == 0){
		qunlock(&iplock);
		return -1;
	}
	r = 0;
	if((b = blockalloc(n)) != nil){
		memmove(b->wp, s, n);
		b->wp += n;
		p = blockpush(b, Udphdr);
		hnputs(p, Port);
		hnputs(p+2, port);
		hnputs(p+4, n + Udphdr);
		hnputs(p+6, 0);
		r = ipoput(b, Ptudp, src, addr, Ttl, 0);
	}
	qunlock(&iplock);
	return r;
}

static int
never(void *v)
{
	USED(v);
	return 0;
}

static void
netlogproc(void *v)
{
	static char buf[Linemax];
	static Rendez r;
	char *e;
	u64 at;
	long n;

	USED(v);
	bigunlock();
	at = 0;
	for(;;){
		n = kmesgfrom(buf, sizeof buf, &at);
		e = memchr(buf, '\n', n);
		if(n == 0 || (e == nil && n < (long)sizeof buf) || sendline(buf, e != nil ? e - buf : n) < 0){
			tsleepkeep(&r, never, nil, Everyms);	/* nothing, half a line, or nowhere to send it */
			continue;
		}
		at += e != nil ? e + 1 - buf : n;
	}
}

/* at boot, once there can be processes */
void
netloginit(void)
{
	char arg[32], *p;

	if(bootarg("netlog", arg, sizeof arg) == nil)
		return;
	p = parseip(arg, &addr);
	if(p == nil || (*p != 0 && *p != '!')){
		print("torch: netlog: not an address!port: %s\n", arg);
		return;
	}
	port = Port;
	if(*p == '!'){
		if(waserror()){
			print("torch: netlog: %s\n", up->errstr);
			return;
		}
		port = parsenum(p+1, 1, 65535);
		poperror();
	}
	if(kproc("knetlog", netlogproc, nil) == nil)
		print("torch: netlog: no memory\n");
}
