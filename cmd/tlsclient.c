#include <u.h>
#include <libc.h>
#include <sec.h>

/*
 * tlsclient [-r roots] [-n name] address [command [arg...]]: dial(1) over
 * TLS (tlsclient(1)). The server's certificate must be for the machine
 * the address names (or -n's name) and come from a root in the file
 * roots (/lib/tls/roots).
 */

enum {
	Bufsize	= 8192,
};

static void
usage(void)
{
	fprint(2, "usage: tlsclient [-r roots] [-n name] address [command [arg ...]]\n");
	exits("usage");
}

static void
copy(int from, int to)
{
	static char buf[Bufsize];
	long n;

	while((n = read(from, buf, sizeof buf)) > 0)
		if(write(to, buf, n) != n)
			break;
}

void
main(int argc, char **argv)
{
	char addr[256], path[256], *roots, *name, *p, *q;
	int net, fd, pid;

	argv0 = "tlsclient";
	roots = nil;
	name = nil;
	ARGBEGIN{
	case 'r':
		roots = EARGF(usage());
		break;
	case 'n':
		name = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	if(argc < 1)
		usage();
	strecpy(addr, addr + sizeof addr, netmkaddr(argv[0], "tcp", "https"));
	if((net = dial(addr, nil, nil, nil)) < 0)
		sysfatal("%s: %r", argv[0]);
	if(name == nil){
		/* the machine: net!machine!service */
		name = (p = strchr(addr, '!')) != nil ? p+1 : addr;
		if((q = strchr(name, '!')) != nil)
			*q = 0;
	}
	if((fd = tlsclient(net, name, roots)) < 0)
		sysfatal("%r");
	close(net);
	if(argc > 1){
		dup(fd, 0);
		dup(fd, 1);
		close(fd);
		exec(argv[1], &argv[1]);
		if(argv[1][0] != '/'){
			snprint(path, sizeof path, "/bin/%s", argv[1]);
			exec(path, &argv[1]);
		}
		sysfatal("%s: %r", argv[1]);
	}
	switch(pid = fork()){
	case -1:
		sysfatal("fork: %r");
	case 0:
		copy(0, fd);
		exits(nil);
	}
	copy(fd, 1);
	postnote(PNPROC, pid, "kill");
	exits(nil);
}
