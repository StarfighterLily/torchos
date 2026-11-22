#include <u.h>
#include <libc.h>

/*
 * bind [-abcC] new old: make new appear at old (docs/files.md,
 * "Namespaces"). -b and -a make old a union with new before or after
 * what's there; -c lets files be created in new through it; -C asks for
 * a cache (accepted; there isn't one yet).
 */

static void
usage(void)
{
	fprint(2, "usage: bind [-abcC] new old\n");
	exits("usage");
}

void
main(int argc, char *argv[])
{
	int flag;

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
	if(argc != 2)
		usage();
	if(bind(argv[0], argv[1], flag) < 0){
		fprint(2, "bind %s %s: %r\n", argv[0], argv[1]);
		exits("bind");
	}
	exits(nil);
}
