/*
 * hearthck: check a Hearth file system in a file or partition
 * (docs/storage.md, "Tools"; hearthck(8)): Hearth's own check
 * (kernel/port/hearth/check.c) built for user mode, as the host's
 * tools/hearth/hearthck.c is.
 *
 *	hearthck [-v] [-f] [-o offset] [-s size] file
 *
 * Prints each problem found, and exits with "errors" if there were any;
 * -v adds a line of totals. It changes nothing, unless -f: that replays
 * the journal, mends what it can (lib/libhearth/fix.c), and exits with
 * "mended" if there were problems and now there are none. -o says the
 * file system begins that many bytes into the file, -s that its place is
 * that long.
 */
#include "hearthsys.h"		/* u.h and libc.h first */
#include "hearth.h"

static noreturn void
usage(void)
{
	fprint(2, "usage: hearthck [-v] [-f] [-o offset] [-s size] file\n");
	exits("usage");
}

static u64
size(char *s)
{
	char *e;
	u64 n;

	n = 0;
	for(e = s; *e >= '0' && *e <= '9'; e++)
		n = n*10 + (*e - '0');
	if(e == s)
		usage();
	switch(*e){
	case 'k': case 'K': n *= 1024; e++; break;
	case 'm': case 'M': n *= 1024*1024; e++; break;
	case 'g': case 'G': n *= 1024*1024*1024; e++; break;
	}
	if(*e != 0)
		usage();
	return n;
}

void
main(int argc, char **argv)
{
	Bdev *dev;
	Dir d;
	u64 base, sz, most;
	int verbose, fix, fd, n, left;

	verbose = fix = 0;
	base = sz = 0;
	ARGBEGIN{
	case 'v': verbose = 1; break;
	case 'f': fix = 1; break;
	case 'o': base = size(EARGF(usage())); break;
	case 's': sz = size(EARGF(usage())); break;
	default: usage();
	}ARGEND
	if(argc != 1)
		usage();
	fd = open(argv[0], fix ? ORDWR : OREAD);
	if(fd < 0 || dirfstat(fd, &d) < 0){
		fprint(2, "hearthck: %s: %r\n", argv[0]);
		exits("open");
	}
	most = (u64)d.length > base ? d.length - base : 0;
	if(sz == 0 || sz > most)
		sz = most;
	dev = bdevopen(fd, base, sz / Bsize);
	if(dev == nil){
		fprint(2, "hearthck: out of memory\n");
		exits("memory");
	}
	if(fix)
		n = hfix(dev, verbose, &left);
	else
		left = n = hcheck(dev, verbose);
	if(waserror()){
		fprint(2, "hearthck: %s\n", herrstr());
		exits("errors");
	}
	bdevclose(dev);
	poperror();
	exits(left != 0 ? "errors" : n != 0 ? "mended" : nil);
}
