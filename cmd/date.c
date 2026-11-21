#include <u.h>
#include <libc.h>

/*
 * date [-n] [seconds]: the time now, or the one given, in UTC; -n as
 * seconds since 1970.
 */

void
main(int argc, char *argv[])
{
	vlong t;
	int nflag;

	nflag = 0;
	ARGBEGIN{
	case 'n':
		nflag = 1;
		break;
	default:
		fprint(2, "usage: date [-n] [seconds]\n");
		exits("usage");
	}ARGEND
	t = argc > 0 ? strtol(argv[0], nil, 10) : time(nil);
	if(nflag)
		print("%lld\n", t);
	else
		print("%s", asctime(gmtime(t)));
	exits(nil);
}
