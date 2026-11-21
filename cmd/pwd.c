#include <u.h>
#include <libc.h>

/*
 * pwd: the current directory, by the name it was reached by (fd2path
 * of ".", as Plan 9's getwd).
 */

void
main(int argc, char *argv[])
{
	char buf[1024];
	int fd;

	USED(argc);
	USED(argv);
	if((fd = open(".", OREAD)) < 0)
		sysfatal("can't open .: %r");
	if(fd2path(fd, buf, sizeof buf) < 0)
		sysfatal("fd2path: %r");
	print("%s\n", buf);
	exits(nil);
}
