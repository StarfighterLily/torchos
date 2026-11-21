#include <u.h>
#include <libc.h>

/*
 * wc [-lwc] [file...]: lines, words and bytes, of each file and in all
 * if there are more than one, or of standard input. The options pick
 * which counts are printed, always in that order.
 */

static char buf[8192];
static vlong tl, tw, tc;
static int lflag, wflag, cflag;

static void
show(vlong l, vlong w, vlong c, char *name)
{
	char line[128], *p, *e;

	p = line;
	e = line + sizeof line;
	if(lflag)
		p += snprint(p, e - p, "%7lld ", l);
	if(wflag)
		p += snprint(p, e - p, "%7lld ", w);
	if(cflag)
		p += snprint(p, e - p, "%7lld ", c);
	if(name != nil)
		snprint(p, e - p, "%s", name);
	else if(p > line)
		p[-1] = 0;
	print("%s\n", line);
}

static int
wc(int fd, char *name)
{
	vlong l, w, c;
	long n, i;
	int inword, ch;

	l = w = c = 0;
	inword = 0;
	while((n = read(fd, buf, sizeof buf)) > 0){
		c += n;
		for(i = 0; i < n; i++){
			ch = buf[i];
			if(ch == '\n')
				l++;
			if(ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\v' || ch == '\f')
				inword = 0;
			else if(!inword){
				inword = 1;
				w++;
			}
		}
	}
	if(n < 0){
		fprint(2, "wc: error reading %s: %r\n", name != nil ? name : "<stdin>");
		return -1;
	}
	show(l, w, c, name);
	tl += l;
	tw += w;
	tc += c;
	return 0;
}

void
main(int argc, char *argv[])
{
	char *status;
	int fd, i;

	ARGBEGIN{
	case 'l':
		lflag = 1;
		break;
	case 'w':
		wflag = 1;
		break;
	case 'c':
		cflag = 1;
		break;
	default:
		fprint(2, "usage: wc [-lwc] [file...]\n");
		exits("usage");
	}ARGEND
	if(!lflag && !wflag && !cflag)
		lflag = wflag = cflag = 1;
	status = nil;
	if(argc == 0){
		if(wc(0, nil) < 0)
			status = "errors";
		exits(status);
	}
	for(i = 0; i < argc; i++){
		if((fd = open(argv[i], OREAD)) < 0){
			fprint(2, "wc: %s: %r\n", argv[i]);
			status = "errors";
			continue;
		}
		if(wc(fd, argv[i]) < 0)
			status = "errors";
		close(fd);
	}
	if(argc > 1)
		show(tl, tw, tc, "total");
	exits(status);
}
