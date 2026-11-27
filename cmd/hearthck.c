/*
 * hearthck: check a Hearth file system in a file or partition
 * (docs/storage.md, "Tools"; hearthck(8)): Hearth's own check
 * (kernel/port/hearth/check.c) built for user mode, as the host's
 * tools/hearth/hearthck.c is.
 *
 *	hearthck [-v] file
 *
 * Prints each problem found, and exits with "errors" if there were any;
 * -v adds a line of totals. It changes nothing.
 */
#include "hearthsys.h"		/* u.h and libc.h first */
#include "hearth.h"

static noreturn void
usage(void)
{
	fprint(2, "usage: hearthck [-v] file\n");
	exits("usage");
}

void
main(int argc, char **argv)
{
	Bdev *dev;
	Dir d;
	int verbose, fd, n;

	verbose = 0;
	ARGBEGIN{
	case 'v': verbose = 1; break;
	default: usage();
	}ARGEND
	if(argc != 1)
		usage();
	fd = open(argv[0], OREAD);
	if(fd < 0 || dirfstat(fd, &d) < 0){
		fprint(2, "hearthck: %s: %r\n", argv[0]);
		exits("open");
	}
	dev = bdevopen(fd, d.length / Bsize);
	if(dev == nil){
		fprint(2, "hearthck: out of memory\n");
		exits("memory");
	}
	n = hcheck(dev, verbose);
	if(waserror()){
		fprint(2, "hearthck: %s\n", herrstr());
		exits("errors");
	}
	bdevclose(dev);
	poperror();
	exits(n != 0 ? "errors" : nil);
}
