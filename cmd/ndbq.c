#include <u.h>
#include <libc.h>

/*
 * ndbq address ...: what the connection server makes of each (ndbq(1)), a
 * line for each way to dial it. ndbq -d name [ip|ptr|cname]: what the
 * resolver says of a name.
 */

static void
usage(void)
{
	fprint(2, "usage: ndbq address ...\n\tndbq -d name [ip|ptr|cname]\n");
	exits("usage");
}

static int
ask(char *file, char *q)
{
	char buf[1024];
	int fd, n;

	if((fd = open(file, ORDWR)) < 0){
		fprint(2, "ndbq: %s: %r\n", file);
		return -1;
	}
	if(write(fd, q, strlen(q)) < 0){
		fprint(2, "ndbq: %r\n");
		close(fd);
		return -1;
	}
	seek(fd, 0, 0);
	while((n = read(fd, buf, sizeof buf - 1)) > 0){
		buf[n] = 0;
		print("%s\n", buf);
	}
	close(fd);
	return 0;
}

void
main(int argc, char **argv)
{
	char q[512];
	int dns, i, bad;

	argv0 = "ndbq";
	dns = 0;
	ARGBEGIN{
	case 'd':
		dns = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc < 1 || (dns && argc > 2))
		usage();
	bad = 0;
	if(dns){
		snprint(q, sizeof q, "%s %s", argv[0], argc > 1 ? argv[1] : "ip");
		bad = ask("/net/dns", q) < 0;
	}else
		for(i = 0; i < argc; i++)
			if(ask("/net/cs", argv[i]) < 0)
				bad = 1;
	exits(bad ? "query" : nil);
}
