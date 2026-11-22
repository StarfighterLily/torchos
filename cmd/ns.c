#include <u.h>
#include <libc.h>

/*
 * ns [pid]: a process's namespace (its own when no pid is given, which
 * is the shell's it shares) as the bind commands that make it again, as
 * /proc/pid/ns reads them (docs/files.md, "Namespaces").
 */

void
main(int argc, char *argv[])
{
	char name[64], buf[8192];
	long n;
	int fd, pid;

	ARGBEGIN{
	default:
		goto Usage;
	}ARGEND
	if(argc == 0){
		pid = getpid();
	}else if(argc == 1)
		pid = atoi(argv[0]);
	else{
	Usage:
		fprint(2, "usage: ns [pid]\n");
		exits("usage");
	}
	snprint(name, sizeof name, "/proc/%d/ns", pid);
	if((fd = open(name, OREAD)) < 0){
		fprint(2, "ns: %s: %r\n", name);
		exits("open");
	}
	while((n = read(fd, buf, sizeof buf)) > 0)
		write(1, buf, n);
	if(n < 0){
		fprint(2, "ns: %s: %r\n", name);
		exits("read");
	}
	exits(nil);
}
