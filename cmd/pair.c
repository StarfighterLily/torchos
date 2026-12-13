#include <u.h>
#include <libc.h>
#include <sec.h>

/*
 * pair: introduce two of the owner's machines (docs/network.md,
 * "Pairing"; pair(1)).
 *
 *	pair [-k keys] [-n name] [-p profile] [address]
 *	pair [-k keys] -l
 *	pair [-k keys] -d name
 *
 * With an address it calls the pair service there; without, it waits for
 * one call to its own. The two run Noise's XX handshake through each
 * one's Tinderbox (keys, /n/keys), each shows six digits from the
 * handshake's hash, and the owner, having seen the same on both, answers
 * yes on each (on the standard input). Each sends the other its answer,
 * sealed, and only if both said yes does each keep the other: by its own
 * name, or the one -n gives, with the export profile -p names (default).
 * -l lists the peers, -d forgets one.
 */

static char *keys = "/n/keys";

static void
usage(void)
{
	fprint(2, "usage: pair [-k keys] [-n name] [-p profile] [address]\n\tpair [-k keys] -l\n\tpair [-k keys] -d name\n");
	exits("usage");
}

static void
ctl(char *s)
{
	char path[128];
	int fd, n;

	snprint(path, sizeof path, "%s/ctl", keys);
	if((fd = open(path, OWRITE)) < 0)
		sysfatal("%s: %r", path);
	n = strlen(s);
	if(write(fd, s, n) != n)
		sysfatal("%r");
	close(fd);
}

static void
list(void)
{
	char path[128], buf[1024];
	int fd, n;

	snprint(path, sizeof path, "%s/peers", keys);
	if((fd = open(path, OREAD)) < 0)
		sysfatal("%s: %r", path);
	while((n = read(fd, buf, sizeof buf)) > 0)
		write(1, buf, n);
	close(fd);
}

/* the connection: a call to address's pair service, or the first to ours */
static int
connect(char *addr)
{
	char dir[Netdirlen], ndir[Netdirlen];
	int afd, cfd, fd;

	if(addr != nil){
		if((fd = dial(netmkaddr(addr, "tcp", "pair"), nil, nil, nil)) < 0)
			sysfatal("dial %s: %r", addr);
		return fd;
	}
	if((afd = announce("tcp!*!pair", dir)) < 0)
		sysfatal("announce: %r");
	print("waiting for the other machine's call\n");
	if((cfd = listen(dir, ndir)) < 0)
		sysfatal("listen: %r");
	if((fd = accept(cfd, ndir)) < 0)
		sysfatal("accept: %r");
	close(cfd);
	close(afd);
	return fd;
}

/* the owner's answer, a line of the standard input */
static int
yes(void)
{
	char buf[16];
	int n, k;

	for(n = 0; n < (int)sizeof buf - 1; n++){
		k = read(0, buf+n, 1);
		if(k <= 0 || buf[n] == '\n')
			break;
	}
	buf[n] = 0;
	return strcmp(buf, "yes") == 0;
}

void
main(int argc, char **argv)
{
	char *name, *profile, *addr, buf[256], hex[2*Keylen+1];
	uchar ans[8];
	Handshake h;
	int fd, ours, theirs, n;
	u32 digits;

	argv0 = "pair";
	name = nil;
	profile = "default";
	ARGBEGIN{
	case 'k':
		keys = EARGF(usage());
		break;
	case 'n':
		name = EARGF(usage());
		break;
	case 'p':
		profile = EARGF(usage());
		break;
	case 'l':
		if(argc != 1)
			usage();
		list();
		exits(nil);
	case 'd':
		name = EARGF(usage());
		if(argc != 1)
			usage();
		snprint(buf, sizeof buf, "del %s", name);
		ctl(buf);
		exits(nil);
	default:
		usage();
	}ARGEND
	if(argc > 1)
		usage();
	addr = argc == 1 ? argv[0] : nil;

	fd = connect(addr);
	if(handshake(keys, addr != nil ? "call xx" : "answer xx", fd, &h) < 0)
		sysfatal("handshake: %r");
	digits = ((u32)h.hash[0]<<24 | h.hash[1]<<16 | h.hash[2]<<8 | h.hash[3]) % 1000000;
	print("the other machine calls itself %s\n", h.name);
	print("both must show the digits %06d\n", digits);
	print("the same on both? ");
	ours = yes();

	/* each end's answer to the other, sealed; both must be yes */
	strcpy((char*)ans, ours ? "yes" : "no");
	if(sealrec(fd, &h.send, ans, strlen((char*)ans)) < 0)
		sysfatal("sending the answer: %r");
	n = openrec(fd, &h.recv, ans, sizeof ans - 1);
	if(n < 0)
		sysfatal("the other end's answer: %r");
	ans[n] = 0;
	theirs = strcmp((char*)ans, "yes") == 0;
	close(fd);
	crypto_wipe(&h.send, sizeof h.send);
	crypto_wipe(&h.recv, sizeof h.recv);
	if(!ours)
		sysfatal("not paired: the answer here was no");
	if(!theirs)
		sysfatal("not paired: the other machine's answer was no");

	if(name == nil)
		name = h.name;
	enc16(hex, sizeof hex, h.key, Keylen);
	snprint(buf, sizeof buf, "add %s %s %s", name, hex, profile);
	ctl(buf);
	print("paired with %s\n", name);
	exits(nil);
}
