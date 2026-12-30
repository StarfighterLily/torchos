#include <u.h>
#include <libc.h>

/*
 * srv [-abcC] address [name [old]]: call a 9P server, post the connection
 * in /srv as name (the address, if none is given), and mount it at old if
 * that's given (srv(1), Plan 9's). The post is one connection for all who
 * mount it. The call isn't sealed: import(1) is for one's own machines.
 */

static char *name;	/* /srv/..., while it's a post with nothing posted */

/* ^C while the other end is waited for: an empty post would keep its name from everyone */
static void
giveup(void *u, char *msg)
{
	USED(u);
	USED(msg);
	if(name != nil)
		remove(name);
	noted(NDFLT);
}

static void
usage(void)
{
	fprint(2, "usage: srv [-abcC] address [name [old]]\n");
	exits("usage");
}

void
main(int argc, char *argv[])
{
	char *post, *addr, vers[32], num[16];
	int fd, sfd, flag;

	argv0 = "srv";
	flag = MREPL;
	ARGBEGIN{
	case 'a':
		flag = (flag & ~MORDER) | MAFTER;
		break;
	case 'b':
		flag = (flag & ~MORDER) | MBEFORE;
		break;
	case 'c':
		flag |= MCREATE;
		break;
	case 'C':
		flag |= MCACHE;
		break;
	default:
		usage();
	}ARGEND
	if(argc < 1 || argc > 3)
		usage();
	addr = argv[0];
	post = argc > 1 ? argv[1] : addr;
	if(post[0] == 0 || strchr(post, '/') != nil)
		sysfatal("%s: a post's name has no / in it", post);
	if((post = smprint("/srv/%s", post)) == nil)
		sysfatal("no memory");
	/* the post first: if the name is taken, nobody is called */
	if((sfd = create(post, OWRITE, 0600)) < 0)
		sysfatal("%s: %r", post);
	name = post;
	notify(giveup);
	if((fd = dial(netmkaddr(addr, "tcp", "9fs"), nil, nil, nil)) < 0){
		fprint(2, "srv: %s: %r\n", addr);
		remove(name);
		exits("dial");
	}
	strcpy(vers, "9P2000");
	if(fversion(fd, 0, vers, sizeof vers) < 0){
		fprint(2, "srv: %s: %r\n", addr);
		remove(name);
		exits("version");
	}
	snprint(num, sizeof num, "%d", fd);
	if(write(sfd, num, strlen(num)) < 0){
		fprint(2, "srv: %s: %r\n", name);
		remove(name);
		exits("post");
	}
	close(sfd);
	name = nil;
	if(argc == 3 && mount(fd, -1, argv[2], flag, "") < 0){
		fprint(2, "srv: mount %s: %r\n", argv[2]);
		remove(post);
		exits("mount");
	}
	exits(nil);
}
