#include <u.h>
#include <libc.h>

/*
 * import: another machine's files in this one's namespace (docs/network.md,
 * "Your machines as one system"; import(1)).
 *
 *	import [-abc] -u address remote local
 *	import -d
 *
 * The first calls the 9P server at address and mounts its tree remote at
 * local, the flags being mount's. -u says that the link isn't sealed:
 * sealed ones, by a machine's name, are N13's. -d is for developing: if the
 * kernel's command line has devhost=10.0.2.2!5640, what's served there is
 * mounted at /n/host, once the network is up; if not, it does nothing.
 */

enum {
	Ncmd	= 1024,
	Waitms	= 100,
	Maxwait	= 300,		/* of them: half a minute */
};

static void
usage(void)
{
	fprint(2, "usage: import [-abc] -u address remote local\n\timport -d\n");
	exits("usage");
}

/* what devhost= is on the kernel's command line, or nil */
static char*
devhost(void)
{
	static char cmd[Ncmd];
	char *f[64];
	int fd, n, i;

	if((fd = open("#c/bootargs", OREAD)) < 0)
		return nil;
	n = read(fd, cmd, sizeof cmd - 1);
	close(fd);
	if(n <= 0)
		return nil;
	cmd[n] = 0;
	n = getfields(cmd, f, nelem(f), 1, " \t\n");
	for(i = 0; i < n; i++)
		if(strncmp(f[i], "devhost=", 8) == 0)
			return f[i] + 8;
	return nil;
}

/* wait for DHCP to have said who we are */
static void
waitnet(void)
{
	Dir d;
	int i;

	for(i = 0; i < Maxwait; i++){
		char buf[16];
		int fd, n;

		if(dirstat("/net/ndb", &d) < 0)
			return;
		if((fd = open("/net/ndb", OREAD)) < 0)
			return;
		n = read(fd, buf, sizeof buf);
		close(fd);
		if(n > 0)
			return;
		sleep(Waitms);
	}
}

static void
import(char *addr, char *remote, char *local, int flag)
{
	int fd;

	if((fd = dial(netmkaddr(addr, "tcp", "9fs"), nil, nil, nil)) < 0)
		sysfatal("%s: %r", addr);
	if(mount(fd, -1, local, flag, strcmp(remote, "/") == 0 ? "" : remote) < 0)
		sysfatal("mount %s: %r", local);
}

void
main(int argc, char **argv)
{
	int flag, dev, unsealed;
	char *h;

	argv0 = "import";
	flag = MREPL;
	dev = unsealed = 0;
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
	case 'd':
		dev = 1;
		break;
	case 'u':
		unsealed = 1;
		break;
	default:
		usage();
	}ARGEND
	if(dev){
		if(argc != 0)
			usage();
		if((h = devhost()) == nil)
			exits(nil);
		waitnet();
		import(h, "/", "/n/host", MREPL|MCREATE);
		exits(nil);
	}
	if(argc != 3)
		usage();
	if(!unsealed)
		sysfatal("sealed links aren't here yet: -u for one that isn't");
	import(argv[0], argv[1], argv[2], flag);
	exits(nil);
}
