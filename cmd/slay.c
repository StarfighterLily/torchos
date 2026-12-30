#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * slay name...: the commands that would kill every process of each name
 * (slay(1)), for a look before they're run by rc: slay lua | rc. Plan 9's
 * way; kill(1) doesn't ask.
 */

typedef struct P P;
struct P {
	int	pid;
	char	name[32];
	char	state[32];
};

static int
cmppid(const void *a, const void *b)
{
	return ((P*)a)->pid - ((P*)b)->pid;
}

static int
readstatus(P *p)
{
	char path[64], buf[256], *f[3];
	int fd, n;

	snprint(path, sizeof path, "/proc/%d/status", p->pid);
	if((fd = open(path, OREAD)) < 0)
		return -1;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if(n <= 0)
		return -1;
	buf[n] = 0;
	if(getfields(buf, f, 3, 1, " \t\n") < 2)
		return -1;
	strecpy(p->name, p->name + sizeof p->name, f[0]);
	strecpy(p->state, p->state + sizeof p->state, f[1]);
	return 0;
}

void
main(int argc, char *argv[])
{
	Biobuf out;
	char *status;
	Dir *d;
	P *p;
	long n, k, i;
	int fd, a, found;

	ARGBEGIN{
	default:
		argc = 0;
	}ARGEND
	if(argc <= 0){
		fprint(2, "usage: slay name...\n");
		exits("usage");
	}
	if((fd = open("/proc", OREAD)) < 0 || (n = dirread(fd, &d)) < 0)
		sysfatal("/proc: %r");
	close(fd);
	if((p = malloc((n + 1) * sizeof *p)) == nil)
		sysfatal("no memory");
	k = 0;
	for(i = 0; i < n; i++){
		p[k].pid = atoi(d[i].name);
		if(p[k].pid != getpid() && readstatus(&p[k]) == 0)
			k++;
	}
	qsort(p, k, sizeof *p, cmppid);
	Binit(&out, 1, OWRITE);
	status = nil;
	for(a = 0; a < argc; a++){
		found = 0;
		for(i = 0; i < k; i++)
			if(strcmp(p[i].name, argv[a]) == 0){
				Bprint(&out, "kill %d\t# %s %s\n", p[i].pid, p[i].name, p[i].state);
				found = 1;
			}
		if(!found){
			fprint(2, "slay: %s: no such process\n", argv[a]);
			status = "errors";
		}
	}
	Bterm(&out);
	exits(status);
}
