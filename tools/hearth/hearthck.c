/*
 * hearthck: check a Hearth file system in a file (docs/storage.md, "Tools").
 *
 *	hearthck [-v] [-f] [-o offset] [-s size] image
 *
 * Prints each problem found and exits 1 if there were any; -v adds a
 * line of totals. It changes nothing, unless -f: that replays the
 * journal, mends what it can, and exits 3 if there were problems and
 * now there are none. -o says the file system begins that many bytes
 * into the image (a partition of a disk's image), and -s that its place
 * is that long.
 */
#include "hearthsys.h"
#include "hearth.h"
#include <time.h>

static noreturn void
usage(void)
{
	fprintf(stderr, "usage: hearthck [-v] [-f] [-o offset] [-s size] image\n");
	exit(2);
}

static u64
size(char *s)
{
	char *e;
	u64 n;

	if(s == nil)
		usage();
	n = strtoull(s, &e, 0);
	switch(*e){
	case 'k': case 'K': n *= 1024; e++; break;
	case 'm': case 'M': n *= 1024*1024; e++; break;
	case 'g': case 'G': n *= 1024*1024*1024; e++; break;
	}
	if(*e != 0 || e == s)
		usage();
	return n;
}

int
main(int argc, char **argv)
{
	Bdev *dev;
	u64 base, sz;
	int verbose, fix, i, n, left;

	verbose = fix = 0;
	base = sz = 0;
	for(i = 1; i < argc && argv[i][0] == '-'; i++)
		if(strcmp(argv[i], "-v") == 0)
			verbose = 1;
		else if(strcmp(argv[i], "-f") == 0)
			fix = 1;
		else if(strcmp(argv[i], "-o") == 0)
			base = size(argv[++i]);
		else if(strcmp(argv[i], "-s") == 0)
			sz = size(argv[++i]);
		else
			usage();
	if(i != argc-1)
		usage();
	dev = bdevfile(argv[i], base, sz / Bsize, 0);
	if(dev == nil){
		fprintf(stderr, "hearthck: %s: can't open\n", argv[i]);
		return 2;
	}
	if(fix){
		hosttime = (vlong)time(nil) * 1000000000LL;
		n = hfix(dev, verbose, &left);
		bdevclose(dev);
		return left != 0 ? 1 : n != 0 ? 3 : 0;
	}
	n = hcheck(dev, verbose);
	bdevclose(dev);
	return n != 0;
}
