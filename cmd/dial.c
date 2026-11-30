#include <u.h>
#include <libc.h>

/*
 * dial address [command [arg...]]: call address, and run the command with
 * the connection as its standard input and output; with none, copy
 * standard input to it and it to standard output until it ends (dial(1)).
 */

enum {
	Bufsize	= 8192,
};

static void
usage(void)
{
	fprint(2, "usage: dial address [command [arg ...]]\n");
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
	char path[256];
	int fd, pid;

	argv0 = "dial";
	ARGBEGIN{
	default:
		usage();
	}ARGEND
	if(argc < 1)
		usage();
	if((fd = dial(netmkaddr(argv[0], "tcp", nil), nil, nil, nil)) < 0)
		sysfatal("%s: %r", argv[0]);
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
