#include <u.h>
#include <libc.h>

/*
 * mount [-abcC] server old [spec]: put the tree a 9P server serves at old
 * (docs/files.md, "Namespaces"). server is a file to open both ways, a
 * post in /srv as a rule; spec chooses which of its trees. The flags are
 * bind's: -b and -a make old a union with it before or after what's
 * there, -c lets files be created in it, -C asks for a cache (accepted;
 * there isn't one yet).
 */

static void
usage(void)
{
	fprint(2, "usage: mount [-abcC] server old [spec]\n");
	exits("usage");
}

void
main(int argc, char *argv[])
{
	int flag, fd;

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
	if(argc != 2 && argc != 3)
		usage();
	if((fd = open(argv[0], ORDWR)) < 0){
		fprint(2, "mount: open %s: %r\n", argv[0]);
		exits("open");
	}
	if(mount(fd, -1, argv[1], flag, argc == 3 ? argv[2] : "") < 0){
		fprint(2, "mount %s %s: %r\n", argv[0], argv[1]);
		exits("mount");
	}
	exits(nil);
}
