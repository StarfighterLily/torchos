#include <u.h>
#include <libc.h>

/*
 * kill pid|name...: end processes, as Flare's kill did, by writing kill
 * to /proc/N/ctl. A number is a pid; anything else is a name, and every
 * process of that name but this one is killed. (slay, which prints the
 * commands instead, is Plan 9's other way.)
 */

static char *status;

static int
killpid(int pid)
{
	char path[64];
	int fd;

	snprint(path, sizeof path, "/proc/%d/ctl", pid);
	if((fd = open(path, OWRITE)) < 0)
		return -1;
	if(write(fd, "kill", 4) != 4){
		close(fd);
		return -1;
	}
	close(fd);
	return 0;
}

static int
isnumber(char *s)
{
	if(*s == 0)
		return 0;
	for(; *s != 0; s++)
		if(*s < '0' || *s > '9')
			return 0;
	return 1;
}

static void
killname(char *name)
{
	char path[64], buf[128], *f[2];
	Dir *d;
	long n, i;
	int fd, k, found, pid;

	if((fd = open("/proc", OREAD)) < 0 || (n = dirread(fd, &d)) < 0)
		sysfatal("/proc: %r");
	close(fd);
	found = 0;
	for(i = 0; i < n; i++){
		pid = atoi(d[i].name);
		if(pid == getpid())
			continue;
		snprint(path, sizeof path, "/proc/%d/status", pid);
		if((fd = open(path, OREAD)) < 0)
			continue;
		k = read(fd, buf, sizeof buf - 1);
		close(fd);
		if(k <= 0)
			continue;
		buf[k] = 0;
		if(getfields(buf, f, 2, 1, " \t\n") < 1 || strcmp(f[0], name) != 0)
			continue;
		found = 1;
		if(killpid(pid) < 0){
			fprint(2, "kill: %d: %r\n", pid);
			status = "errors";
		}
	}
	free(d);
	if(!found){
		fprint(2, "kill: %s: no such process\n", name);
		status = "errors";
	}
}

void
main(int argc, char *argv[])
{
	int i;

	if(argc < 2){
		fprint(2, "usage: kill pid|name...\n");
		exits("usage");
	}
	for(i = 1; i < argc; i++){
		if(!isnumber(argv[i])){
			killname(argv[i]);
			continue;
		}
		if(killpid(atoi(argv[i])) < 0){
			fprint(2, "kill: %s: %r\n", argv[i]);
			status = "errors";
		}
	}
	exits(status);
}
