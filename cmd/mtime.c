#include <u.h>
#include <libc.h>

/*
 * mtime file...: when each was last written, in seconds since 1970, then
 * its name, as Plan 9's: what sort -n puts in order and date reads.
 */

void
main(int argc, char *argv[])
{
	char *status;
	Dir d;
	int i;

	ARGBEGIN{
	default:
		goto Usage;
	}ARGEND
	if(argc == 0){
	Usage:
		fprint(2, "usage: mtime file...\n");
		exits("usage");
	}
	status = nil;
	for(i = 0; i < argc; i++){
		if(dirstat(argv[i], &d) < 0){
			fprint(2, "mtime: %s: %r\n", argv[i]);
			status = "errors";
			continue;
		}
		print("%11u %s\n", d.mtime, argv[i]);
	}
	exits(status);
}
