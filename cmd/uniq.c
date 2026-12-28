#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * uniq [-c|-d|-u] [file]: lines without those the same as the one
 * before. -c how many of each there were, -d only those there were more
 * of, -u only those there was one of.
 */

static Biobuf in, out;
static int how;

static noreturn void
usage(void)
{
	fprint(2, "usage: uniq [-c|-d|-u] [file]\n");
	exits("usage");
}

static void
put(char *s, long n, vlong count)
{
	if((how == 'd' && count == 1) || (how == 'u' && count > 1))
		return;
	if(how == 'c')
		Bprint(&out, "%4lld ", count);
	Bwrite(&out, s, n);
	Bputc(&out, '\n');
}

void
main(int argc, char *argv[])
{
	char *s, *last, *name;
	long n, nlast;
	vlong count;
	int fd;

	ARGBEGIN{
	case 'c':
	case 'd':
	case 'u':
		if(how != 0)
			usage();
		how = ARGC();
		break;
	default:
		usage();
	}ARGEND
	if(argc > 1)
		usage();
	name = argc == 1 ? argv[0] : "<stdin>";
	fd = 0;
	if(argc == 1 && (fd = open(name, OREAD)) < 0)
		sysfatal("%s: %r", name);
	Binit(&in, fd, OREAD);
	Binit(&out, 1, OWRITE);
	last = nil;
	nlast = 0;
	count = 0;
	while((s = Brdstr(&in, '\n', 1)) != nil){
		n = Blinelen(&in);
		if(last != nil && n == nlast && memcmp(s, last, n) == 0){
			count++;
			free(s);
			continue;
		}
		if(last != nil)
			put(last, nlast, count);
		free(last);
		last = s;
		nlast = n;
		count = 1;
	}
	if(in.eof == 0)
		sysfatal("%s: a line too long: %r", name);
	if(in.eof < 0)
		sysfatal("error reading %s: %r", name);
	if(last != nil)
		put(last, nlast, count);
	if(Bterm(&out) < 0)
		sysfatal("write error: %r");
	exits(nil);
}
