#include <u.h>
#include <libc.h>

/*
 * unmount [new] old: take new out of the union at old, or everything
 * bound at old (docs/files.md, "Namespaces").
 */

void
main(int argc, char *argv[])
{
	int r;

	ARGBEGIN{
	default:
		goto Usage;
	}ARGEND
	if(argc == 1)
		r = unmount(nil, argv[0]);
	else if(argc == 2)
		r = unmount(argv[0], argv[1]);
	else{
	Usage:
		fprint(2, "usage: unmount [new] old\n");
		exits("usage");
	}
	if(r < 0){
		fprint(2, "unmount: %r\n");
		exits("unmount");
	}
	exits(nil);
}
