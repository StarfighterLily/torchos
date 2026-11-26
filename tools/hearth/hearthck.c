/*
 * hearthck: check a Hearth file system in a file (docs/storage.md, "Tools").
 *
 *	hearthck [-v] image
 *
 * Prints each problem found and exits 1 if there were any; -v adds a
 * line of totals. It changes nothing (-f, fixing, is still to come).
 */
#include "hearthsys.h"
#include "hearth.h"

int
main(int argc, char **argv)
{
	Bdev *dev;
	int verbose, n;
	char *image;

	verbose = 0;
	if(argc == 3 && strcmp(argv[1], "-v") == 0)
		verbose = 1;
	else if(argc != 2 || argv[1][0] == '-'){
		fprintf(stderr, "usage: hearthck [-v] image\n");
		return 2;
	}
	image = argv[argc-1];
	dev = bdevfile(image, 0, 0);
	if(dev == nil){
		fprintf(stderr, "hearthck: %s: can't open\n", image);
		return 2;
	}
	n = hcheck(dev, verbose);
	bdevclose(dev);
	return n != 0;
}
