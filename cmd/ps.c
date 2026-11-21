#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * ps: the processes, from /proc/N/status ("name state parent KB", #p),
 * in pid order, as Flare's ps printed them. A process that ends between
 * the directory read and its status is left out.
 */

typedef struct Ps Ps;
struct Ps {
	int	pid;
	int	ppid;
	long	kb;
	char	name[32];
	char	state[32];
};

static int
cmppid(const void *a, const void *b)
{
	return ((Ps*)a)->pid - ((Ps*)b)->pid;
}

static int
readstatus(int pid, Ps *p)
{
	char path[64], buf[256], *f[5];
	int fd, n;

	snprint(path, sizeof path, "/proc/%d/status", pid);
	if((fd = open(path, OREAD)) < 0)
		return -1;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if(n <= 0)
		return -1;
	buf[n] = 0;
	if(getfields(buf, f, 5, 1, " \t\n") < 4)
		return -1;
	p->pid = pid;
	strecpy(p->name, p->name + sizeof p->name, f[0]);
	strecpy(p->state, p->state + sizeof p->state, f[1]);
	p->ppid = atoi(f[2]);
	p->kb = strtol(f[3], nil, 10);
	return 0;
}

void
main(int argc, char *argv[])
{
	Biobuf out;
	Dir *d;
	Ps *ps;
	long n, i, k;
	int fd;

	USED(argc);
	USED(argv);
	if((fd = open("/proc", OREAD)) < 0)
		sysfatal("/proc: %r");
	n = dirread(fd, &d);
	close(fd);
	if(n < 0)
		sysfatal("/proc: %r");
	if((ps = malloc((n + 1) * sizeof *ps)) == nil)
		sysfatal("no memory");
	k = 0;
	for(i = 0; i < n; i++)
		if(readstatus(atoi(d[i].name), &ps[k]) == 0)
			k++;
	qsort(ps, k, sizeof ps[0], cmppid);
	Binit(&out, 1, OWRITE);
	Bprint(&out, "  pid  ppid    mem  state     name\n");
	for(i = 0; i < k; i++)
		Bprint(&out, "%5d %5d %5ldK  %-9s %s\n", ps[i].pid, ps[i].ppid, ps[i].kb, ps[i].state, ps[i].name);
	Bterm(&out);
	exits(nil);
}
