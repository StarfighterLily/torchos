#include <u.h>
#include <libc.h>
#include <ip.h>

/*
 * ping [-q] [-n count] [-i ms] [-s size] address: ICMP echoes, and how
 * long each took to come back. A process reads the answers while another
 * sends; what they share is in memory they both have.
 */

enum {
	Hdrlen	= 8,
	Maxsize	= 8192,
	Maxping	= 10000,
	Waitms	= 2000,		/* for the last to be answered */

	Echoreply = 0,
	Unreach	= 3,
	Exceeded = 11,
};

typedef struct Share Share;
struct Share {
	long	sent;
	long	got;
	long	done;		/* the last one has been sent */
	vlong	when[Maxping];
	uchar	seen[Maxping];
};

static Share *sh;
static int quiet;
static int count = 4;
static int size = 64;

static void
usage(void)
{
	fprint(2, "usage: ping [-q] [-n count] [-i ms] [-s bytes] address\n");
	exits("usage");
}

static void
ignore(void *u, char *note)
{
	USED(u);
	noted(strcmp(note, "alarm") == 0 ? NCONT : NDFLT);
}

static void
reader(int fd)
{
	static uchar buf[Maxsize + 128];
	vlong now;
	int n, seq, i;

	for(;;){
		n = read(fd, buf, sizeof buf);
		now = nsec();
		if(n < 0)
			return;			/* the alarm */
		if(n < Hdrlen)
			continue;
		if(buf[0] == Unreach || buf[0] == Exceeded){
			print("%s\n", buf[0] == Unreach ? "unreachable" : "time exceeded");
			continue;
		}
		seq = nhgets(buf + 6);
		if(buf[0] != Echoreply || seq >= sh->sent || n != size)
			continue;
		for(i = Hdrlen; i < n && buf[i] == (uchar)i; i++)
			;
		if(i < n){
			print("%d: the answer isn't what was sent\n", seq);
			continue;
		}
		if(sh->seen[seq]){
			print("%d: again\n", seq);
			continue;
		}
		sh->seen[seq] = 1;
		sh->got++;
		if(!quiet)
			print("%d: %lld us\n", seq, (now - sh->when[seq]) / 1000);
		if(sh->done && sh->got == sh->sent)
			return;
	}
}

static void
sender(int fd, int ms)
{
	static uchar buf[Maxsize];
	int i;

	memset(buf, 0, Hdrlen);
	buf[0] = 8;
	for(i = Hdrlen; i < size; i++)
		buf[i] = i;
	for(i = 0; i < count; i++){
		if(i > 0)
			sleep(ms);
		hnputs(buf + 6, i);
		sh->when[i] = nsec();
		sh->sent = i+1;
		if(i == count-1)
			sh->done = 1;
		if(write(fd, buf, size) != size)
			fprint(2, "ping: %r\n");
	}
}

void
main(int argc, char **argv)
{
	int fd, ms, pid;

	argv0 = argv[0];
	ms = 1000;
	ARGBEGIN{
	case 'q':
		quiet = 1;
		break;
	case 'n':
		count = atoi(EARGF(usage()));
		break;
	case 'i':
		ms = atoi(EARGF(usage()));
		break;
	case 's':
		size = atoi(EARGF(usage()));
		break;
	default:
		usage();
	}ARGEND
	if(argc != 1 || count < 1 || count > Maxping || size < Hdrlen || size > Maxsize || ms < 0)
		usage();
	if((fd = dial(netmkaddr(argv[0], "icmp", "1"), nil, nil, nil)) < 0)
		sysfatal("%s: %r", argv[0]);
	sh = segattach(0, "shared", nil, sizeof *sh);
	if(sh == nil)
		sysfatal("no memory: %r");
	switch(pid = rfork(RFPROC|RFFDG)){
	case -1:
		sysfatal("rfork: %r");
	case 0:
		sender(fd, ms);
		exits(nil);
	}
	notify(ignore);
	alarm((long)(count-1)*ms + Waitms);
	reader(fd);
	alarm(0);
	postnote(PNPROC, pid, "kill");
	while(waitpid() > 0)
		;
	print("sent %ld received %ld\n", sh->sent, sh->got);
	exits(sh->got == sh->sent ? nil : "lost");
}
