#include <u.h>
#include <libc.h>

/*
 * cat [file...]: the files one after another on standard output, or
 * standard input if there are none. A file that can't be opened is
 * named and skipped, and the status says so.
 */

static char buf[8192];

static int
cat(int fd, char *name)
{
	long n;

	while((n = read(fd, buf, sizeof buf)) > 0)
		if(write(1, buf, n) != n){
			fprint(2, "cat: write error copying %s: %r\n", name);
			return -1;
		}
	if(n < 0){
		fprint(2, "cat: error reading %s: %r\n", name);
		return -1;
	}
	return 0;
}

void
main(int argc, char *argv[])
{
	char *status;
	int fd, i;

	status = nil;
	if(argc == 1){
		if(cat(0, "<stdin>") < 0)
			status = "errors";
		exits(status);
	}
	for(i = 1; i < argc; i++){
		if((fd = open(argv[i], OREAD)) < 0){
			fprint(2, "cat: %s: %r\n", argv[i]);
			status = "errors";
			continue;
		}
		if(cat(fd, argv[i]) < 0)
			status = "errors";
		close(fd);
	}
	exits(status);
}
