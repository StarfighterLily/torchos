#include <u.h>
#include <libc.h>

/*
 * listen [-b] [-n calls] address command [arg...]: announce address, and for
 * each call that comes run the command with the connection as its standard
 * input and output (listen(8)); its errors go where listen's do. With -n
 * it ends after so many calls, once their commands have; with -b it goes
 * into the background as soon as calls can be made.
 */

static void
usage(void)
{
	fprint(2, "usage: listen [-b] [-n calls] address command [arg ...]\n");
	exits("usage");
}

static void
run(char **argv)
{
	char path[256];

	exec(argv[0], argv);
	if(argv[0][0] != '/'){
		snprint(path, sizeof path, "/bin/%s", argv[0]);
		exec(path, argv);
	}
	sysfatal("%s: %r", argv[0]);
}

void
main(int argc, char **argv)
{
	char dir[Netdirlen], ndir[Netdirlen];
	int afd, cfd, fd, calls, i, back;

	argv0 = "listen";
	calls = 0;
	back = 0;
	ARGBEGIN{
	case 'b':
		back = 1;
		break;
	case 'n':
		calls = atoi(EARGF(usage()));
		break;
	default:
		usage();
	}ARGEND
	if(argc < 2)
		usage();
	if((afd = announce(netmkaddr(argv[0], "tcp", nil), dir)) < 0)
		sysfatal("announce %s: %r", argv[0]);
	if(back)
		switch(rfork(RFPROC|RFFDG|RFNOTEG|RFNOWAIT)){
		case -1:
			sysfatal("rfork: %r");
		case 0:
			break;
		default:
			exits(nil);
		}
	for(i = 0; calls == 0 || i < calls; i++){
		if((cfd = listen(dir, ndir)) < 0)
			sysfatal("listen: %r");
		switch(rfork(RFPROC|RFFDG|(calls == 0 ? RFNOWAIT|RFNOTEG : 0))){
		case -1:
			fprint(2, "listen: rfork: %r\n");
			break;
		case 0:
			close(afd);
			if((fd = accept(cfd, ndir)) < 0)
				sysfatal("accept: %r");
			close(cfd);
			dup(fd, 0);
			dup(fd, 1);
			close(fd);
			run(argv+1);
		}
		close(cfd);
	}
	close(afd);
	while(waitpid() > 0)
		;
	exits(nil);
}
