#include <u.h>
#include <libc.h>

/*
 * call [-l] address: a terminal on a connection (call(1); Plan 9 has it as
 * con, which is no name for a file on Windows). Each key goes as
 * it's typed and what comes is shown; with -l a line goes when it's whole,
 * edited and echoed here first. Control-\ ends it, as the other end's
 * hanging up does.
 */

enum {
	Escape	= 0x1c,		/* control-\ */
	Bufsize	= 8192,
};

static void
usage(void)
{
	fprint(2, "usage: call [-l] address\n");
	exits("usage");
}

static volatile int gone;	/* the other end has hung up */

/* ^C isn't for us */
static void
onnote(void *u, char *note)
{
	USED(u);
	if(strcmp(note, "hangup") == 0){
		gone = 1;
		noted(NCONT);
	}
	noted(strcmp(note, "interrupt") == 0 ? NCONT : NDFLT);
}

static void
keys(int net, int lines)
{
	char buf[256];
	int cons, ctl, i, n;

	if((cons = open("/dev/cons", OREAD)) < 0)
		return;
	ctl = -1;
	if(!lines && (ctl = open("/dev/consctl", OWRITE)) >= 0)
		fprint(ctl, "rawon");
	while(!gone){
		n = read(cons, buf, sizeof buf);
		if(n < 0)
			continue;	/* a note */
		if(n == 0)
			break;
		for(i = 0; i < n && buf[i] != Escape; i++)
			if(!lines && buf[i] == '\r')
				buf[i] = '\n';
		if(i > 0 && write(net, buf, i) != i)
			break;
		if(i < n)
			break;
	}
	if(ctl >= 0)
		fprint(ctl, "rawoff");
}

static void
show(int net)
{
	static char buf[Bufsize];
	long n;

	while((n = read(net, buf, sizeof buf)) > 0)
		write(1, buf, n);
}

void
main(int argc, char **argv)
{
	int fd, pid, ppid, lines;

	argv0 = "call";
	lines = 0;
	ARGBEGIN{
	case 'l':
		lines = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc != 1)
		usage();
	if((fd = dial(netmkaddr(argv[0], "tcp", "telnet"), nil, nil, nil)) < 0)
		sysfatal("%s: %r", argv[0]);
	notify(onnote);
	ppid = getpid();
	switch(pid = fork()){
	case -1:
		sysfatal("fork: %r");
	case 0:
		show(fd);
		postnote(PNPROC, ppid, "hangup");	/* whoever waits for a key needn't any more */
		exits(nil);
	}
	keys(fd, lines);
	postnote(PNPROC, pid, "kill");
	waitpid();
	exits(nil);
}
