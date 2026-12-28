#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * cut -b list | -c list | -f list [-d char] [-s] [file...]: of each line
 * only some bytes, characters or fields. A list is numbers from 1 and
 * ranges, 1,3-5,8-, and what's in it comes out in the line's own order.
 */

typedef struct Range Range;
struct Range {
	long	lo;
	long	hi;
};

enum {
	Forever = 0x7FFFFFFF,
};

static Biobuf in, out;
static Range *range;
static int nrange;
static int how;
static int sflag;
static char *sep = "\t";
static int nsep = 1;

static noreturn void
usage(void)
{
	fprint(2, "usage: cut -b list | -c list | -f list [-d char] [-s] [file...]\n");
	exits("usage");
}

static char*
number(char *s, long *n)
{
	if(*s < '0' || *s > '9')
		usage();
	for(*n = 0; *s >= '0' && *s <= '9'; s++)
		if(*n < Forever/10)
			*n = *n*10 + *s - '0';
	if(*n == 0)
		sysfatal("a list counts from 1");
	return s;
}

static void
list(int c, char *s)
{
	Range *r;

	if(how != 0)
		usage();
	how = c;
	if((range = malloc((strlen(s) + 1)*sizeof *range)) == nil)
		sysfatal("out of memory");
	for(;;){
		r = &range[nrange++];
		r->lo = 1;
		if(*s != '-')
			s = number(s, &r->lo);
		else if(s[1] < '0' || s[1] > '9')
			usage();
		r->hi = r->lo;
		if(*s == '-'){
			s++;
			r->hi = Forever;
			if(*s != 0 && *s != ',')
				s = number(s, &r->hi);
			if(r->hi < r->lo)
				sysfatal("a range goes backwards");
		}
		if(*s == 0)
			break;
		if(*s++ != ',')
			usage();
	}
}

static int
wanted(long n)
{
	for(int i = 0; i < nrange; i++)
		if(range[i].lo <= n && n <= range[i].hi)
			return 1;
	return 0;
}

static void
fields(char *s, char *e)
{
	char *p;
	long k;
	int any, more;

	any = 0;
	for(k = 1;; k++){
		for(p = s; p < e && (e - p < nsep || memcmp(p, sep, nsep) != 0); p++)
			;
		more = p < e;
		if(k == 1 && !more){
			/* no separator: the whole line, or none of it */
			if(sflag)
				return;
			Bwrite(&out, s, e - s);
			break;
		}
		if(wanted(k)){
			if(any)
				Bwrite(&out, sep, nsep);
			any = 1;
			Bwrite(&out, s, p - s);
		}
		if(!more)
			break;
		s = p + nsep;
	}
	Bputc(&out, '\n');
}

static void
chars(char *s, char *e)
{
	Rune r;
	int n;

	for(long k = 1; s < e; k++, s += n){
		n = 1;
		if(how == 'c' && (uchar)*s >= Runeself && fullrune(s, e - s))
			n = chartorune(&r, s);
		if(wanted(k))
			Bwrite(&out, s, n);
	}
	Bputc(&out, '\n');
}

static int
cut(int fd, char *name)
{
	char *s;

	Binit(&in, fd, OREAD);
	for(;;){
		if(in.p == in.e)
			Bflush(&out);
		if((s = Brdstr(&in, '\n', 1)) == nil)
			break;
		if(how == 'f')
			fields(s, s + Blinelen(&in));
		else
			chars(s, s + Blinelen(&in));
		free(s);
	}
	if(in.eof == 0)
		sysfatal("%s: a line too long: %r", name);
	if(in.eof < 0){
		fprint(2, "cut: error reading %s: %r\n", name);
		return -1;
	}
	return 0;
}

void
main(int argc, char *argv[])
{
	char *status;
	Rune r;
	int fd;

	ARGBEGIN{
	case 'b':
	case 'c':
	case 'f':
		fd = ARGC();
		list(fd, EARGF(usage()));
		break;
	case 'd':
		sep = EARGF(usage());
		if(strcmp(sep, "\\t") == 0)
			sep = "\t";
		nsep = chartorune(&r, sep);
		if(*sep == 0 || sep[nsep] != 0)
			usage();
		break;
	case 's':
		sflag = 1;
		break;
	default:
		usage();
	}ARGEND
	if(how == 0)
		usage();
	Binit(&out, 1, OWRITE);
	status = nil;
	if(argc == 0 && cut(0, "<stdin>") < 0)
		status = "errors";
	for(; argc > 0; argc--, argv++){
		if((fd = open(*argv, OREAD)) < 0){
			fprint(2, "cut: %s: %r\n", *argv);
			status = "errors";
			continue;
		}
		if(cut(fd, *argv) < 0)
			status = "errors";
		close(fd);
	}
	if(Bterm(&out) < 0)
		sysfatal("write error: %r");
	exits(status);
}
