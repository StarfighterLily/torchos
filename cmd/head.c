#include <u.h>
#include <libc.h>

/*
 * head [-N|-n N|-c N] [file...]: the first N lines (10) or bytes of each
 * file, with its name before it if there are several.
 */

static char buf[8192];
static vlong want = 10;
static int bytes;

static noreturn void
usage(void)
{
	fprint(2, "usage: head [-N | -n N | -c N] [file...]\n");
	exits("usage");
}

static vlong
number(char *s)
{
	vlong n;

	if(*s == 0)
		usage();
	for(n = 0; *s >= '0' && *s <= '9'; s++)
		if(n < 1LL<<56)
			n = n*10 + *s - '0';
	if(*s != 0)
		usage();
	return n;
}

static int
head(int fd, char *name)
{
	vlong left;
	long n, k;

	left = want;
	while(left > 0){
		n = sizeof buf;
		if(bytes && left < n)
			n = left;
		if((n = read(fd, buf, n)) == 0)
			break;
		if(n < 0){
			fprint(2, "head: error reading %s: %r\n", name);
			return -1;
		}
		if(bytes){
			k = n;
			left -= n;
		}else
			for(k = 0; k < n && left > 0; k++)
				if(buf[k] == '\n')
					left--;
		if(write(1, buf, k) != k)
			sysfatal("write error: %r");
	}
	return 0;
}

void
main(int argc, char *argv[])
{
	char *status;
	int fd;

	/* -20 is -n 20 */
	if(argc > 1 && argv[1][0] == '-' && argv[1][1] >= '0' && argv[1][1] <= '9'){
		want = number(argv[1] + 1);
		argv++;
		argc--;
	}
	ARGBEGIN{
	case 'n':
		bytes = 0;
		want = number(EARGF(usage()));
		break;
	case 'c':
		bytes = 1;
		want = number(EARGF(usage()));
		break;
	default:
		usage();
	}ARGEND
	status = nil;
	if(argc == 0 && head(0, "<stdin>") < 0)
		status = "errors";
	for(int i = 0; i < argc; i++){
		if((fd = open(argv[i], OREAD)) < 0){
			fprint(2, "head: %s: %r\n", argv[i]);
			status = "errors";
			continue;
		}
		if(argc > 1)
			print("%s==> %s <==\n", i > 0 ? "\n" : "", argv[i]);
		if(head(fd, argv[i]) < 0)
			status = "errors";
		close(fd);
	}
	exits(status);
}
