#include <u.h>
#include <libc.h>
#include <ip.h>

/*
 * timesync [-dno] [server...]: set the clock by SNTP (RFC 4330;
 * timesync(8)), and every hour again. The servers are those named, or the
 * network's own ($ntp, which DHCP gave), or pool.ntp.org. -o sets it once
 * and ends; -n only says what's wrong with it, in milliseconds; -d says
 * what it does.
 *
 * /dev/time takes whole seconds, so it's written as one begins: the clock
 * is then right to some milliseconds. It's left alone if it's right to a
 * tenth of a second already.
 */

enum {
	Msglen	= 48,
	Tries	= 3,
	Waitms	= 2000,
	Everyms	= 3600*1000,
	Againms	= 60*1000,	/* after a failure */
	Okms	= 100,

	/* the message (RFC 4330, 4) */
	Livnmode = 0,
	Stratum	= 1,
	Originate = 24,
	Receive	= 32,
	Transmit = 40,
	Client	= 4<<3 | 3,	/* version 4, mode client */
	Modeserver = 4,
};

#define Epoch	2208988800ULL	/* 1970, in seconds since 1900 */
#define Sec	1000000000LL

static int debug;

static void
usage(void)
{
	fprint(2, "usage: timesync [-dno] [server ...]\n");
	exits("usage");
}

static void
onalarm(void *u, char *note)
{
	USED(u);
	noted(strcmp(note, "alarm") == 0 ? NCONT : NDFLT);
}

/* a time as NTP writes it, in nanoseconds since 1970 */
static vlong
gettime(uchar *p)
{
	u64 s;

	s = nhgetl(p);
	if(s < 0x80000000U)
		s += 1ULL<<32;		/* after 2036 (RFC 4330, 3) */
	return (vlong)(s - Epoch)*Sec + (vlong)(((u64)nhgetl(p+4) * Sec) >> 32);
}

/* how far behind the clock is, by what server says, in ns: 0, or -1 if it doesn't */
static int
ask(char *server, vlong *off, vlong *rtt)
{
	uchar q[Msglen], m[Msglen+64];
	vlong t1, t2, t3, t4;
	int fd, i, n;

	if((fd = dial(netmkaddr(server, "udp", "ntp"), nil, nil, nil)) < 0)
		return -1;
	for(i = 0; i < Tries; i++){
		memset(q, 0, sizeof q);
		q[Livnmode] = Client;
		/* the server sends it back: what isn't an answer to this one isn't believed */
		t1 = nsec();
		hnputl(q + Transmit, (u32)(t1 >> 20));
		hnputl(q + Transmit + 4, (u32)(t1*2654435761LL));
		if(write(fd, q, sizeof q) != sizeof q)
			break;
		alarm(Waitms);
		n = read(fd, m, sizeof m);
		alarm(0);
		t4 = nsec();
		if(n < Msglen)
			continue;
		if((m[Livnmode] & 7) != Modeserver || m[Stratum] == 0 || m[Livnmode]>>6 == 3 ||
		   memcmp(m + Originate, q + Transmit, 8) != 0)
			continue;	/* not a server, or one that doesn't know */
		t2 = gettime(m + Receive);
		t3 = gettime(m + Transmit);
		*off = ((t2 - t1) + (t3 - t4)) / 2;
		*rtt = (t4 - t1) - (t3 - t2);
		close(fd);
		return 0;
	}
	close(fd);
	werrstr("no answer");
	return -1;
}

static int
set(vlong off)
{
	vlong now, next;
	int fd;

	if((fd = open("/dev/time", OWRITE)) < 0)
		return -1;
	/* wait for a second to begin, by the right time; the last of it without sleeping, which is by the tick */
	now = nsec() + off;
	next = (now/Sec + 1)*Sec;
	if(next - now < 30*1000000LL)
		next += Sec;
	sleep((next - now)/1000000 - 20);
	while(nsec() + off < next)
		;
	if(fprint(fd, "%lld", next/Sec) < 0){
		close(fd);
		return -1;
	}
	close(fd);
	return 0;
}

/* by the first of the servers that answers */
static int
sync(char **servers, int only)
{
	vlong off, rtt, ms;
	int i;

	for(i = 0; servers[i] != nil; i++){
		if(ask(servers[i], &off, &rtt) < 0){
			if(debug)
				fprint(2, "timesync: %s: %r\n", servers[i]);
			continue;
		}
		ms = off / 1000000;
		if(only){
			print("%s: %lld ms\n", servers[i], ms);
			return 0;
		}
		if(debug)
			fprint(2, "timesync: %s: %lld ms off, %lld ms away\n", servers[i], ms, rtt/1000000);
		if(ms > -Okms && ms < Okms)
			return 0;
		return set(off);
	}
	return -1;
}

void
main(int argc, char **argv)
{
	static char *ours[] = {"$ntp", "pool.ntp.org", nil};
	int once, only;

	argv0 = "timesync";
	once = only = 0;
	ARGBEGIN{
	case 'd':
		debug = 1;
		break;
	case 'n':
		only = 1;
		break;
	case 'o':
		once = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc == 0)
		argv = ours;
	notify(onalarm);
	if(once || only){
		if(sync(argv, only) < 0)
			sysfatal("%r");
		exits(nil);
	}
	for(;;)
		sleep(sync(argv, 0) < 0 ? Againms : Everyms);
}
