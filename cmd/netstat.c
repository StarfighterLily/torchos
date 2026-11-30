#include <u.h>
#include <libc.h>

/*
 * netstat [-i] [-n]: the network's conversations, a line each: the
 * protocol, its number, its state, the two ends (netstat(1)). -i gives the
 * interfaces instead, -s each protocol's counts.
 */

static void
usage(void)
{
	fprint(2, "usage: netstat [-is]\n");
	exits("usage");
}

/* the file's first line, or all of it, in buf; "" if it can't be read */
static char*
get(char *buf, int n, int all, char *fmt, char *a, char *b)
{
	char name[128], *p;
	int fd, k;

	buf[0] = 0;
	snprint(name, sizeof name, "/net/%s/%s/%s", a, b, fmt);
	if((fd = open(name, OREAD)) < 0)
		return buf;
	k = read(fd, buf, n-1);
	close(fd);
	buf[k > 0 ? k : 0] = 0;
	if(!all && (p = strchr(buf, '\n')) != nil)
		*p = 0;
	return buf;
}

static int
bynumber(const void *a, const void *b)
{
	return atoi(((Dir*)a)->name) - atoi(((Dir*)b)->name);
}

static void
proto(char *p, int ifcs)
{
	char dir[64], st[512], local[64], remote[64], *sp;
	Dir *d;
	long n, i;
	int fd;

	snprint(dir, sizeof dir, "/net/%s", p);
	if((fd = open(dir, OREAD)) < 0)
		return;
	n = dirread(fd, &d);
	close(fd);
	if(n <= 0)
		return;
	qsort(d, n, sizeof d[0], bynumber);
	for(i = 0; i < n; i++){
		if(!(d[i].mode & DMDIR))
			continue;
		if(get(st, sizeof st, 0, "status", p, d[i].name)[0] == 0)
			continue;
		if(ifcs){
			print("%s\n", st);
			continue;
		}
		if((sp = strchr(st, ' ')) != nil)
			*sp = 0;
		get(local, sizeof local, 0, "local", p, d[i].name);
		get(remote, sizeof remote, 0, "remote", p, d[i].name);
		print("%-5s%-5s%-13s %-22s %s\n", p, d[i].name, st, local, remote);
	}
	free(d);
}

void
main(int argc, char **argv)
{
	static char *protos[] = {"tcp", "udp", "icmp"};
	static char buf[2048];
	int i, ifcs, stats;

	argv0 = "netstat";
	ifcs = stats = 0;
	ARGBEGIN{
	case 'i':
		ifcs = 1;
		break;
	case 's':
		stats = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc != 0)
		usage();
	if(ifcs)
		proto("ipifc", 1);
	else if(stats){
		print("ip:\n%s", get(buf, sizeof buf, 1, "stats", "ipifc", "."));
		for(i = 0; i < (int)nelem(protos); i++)
			print("%s:\n%s", protos[i], get(buf, sizeof buf, 1, "stats", protos[i], "."));
	}else
		for(i = 0; i < (int)nelem(protos); i++)
			proto(protos[i], 0);
	exits(nil);
}
