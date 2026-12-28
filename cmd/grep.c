#include <u.h>
#include <libc.h>
#include <bio.h>
#include <regexp.h>

/*
 * grep [-chilnsv] [-e] pattern [file...]: the lines that match a regular
 * expression, or with -v that don't. What's read is searched many lines
 * at once, for libregexp's ^ and $ are any line's ends and its . stops
 * at them, so most lines aren't looked at one by one.
 */

enum {
	Chunk	= 65536,
};

static Biobuf out;
static Reprog *prog;
static char *pat;
static int cflag, hflag, iflag, lflag, nflag, sflag, vflag;
static int named;		/* a name before each line: there are several files */
static char *buf;
static usize size;
static vlong line;		/* lines before the one looked at */
static vlong count;		/* lines chosen in this file */
static int found;		/* any, in any file */
static char *status;

static noreturn void
usage(void)
{
	fprint(2, "usage: grep [-chilnsv] [-e] pattern [file...]\n");
	exits("usage");
}

/* one more pattern: any of them will do, and a newline is between two as well */
static void
addpat(char *s)
{
	char *p;

	if((p = pat == nil ? strdup(s) : smprint("%s|%s", pat, s)) == nil)
		sysfatal("out of memory");
	free(pat);
	pat = p;
	for(; *p != 0; p++)
		if(*p == '\n')
			*p = '|';
}

/* the lines from b to e, which match or don't: 1 if there's no need to look further */
static int
lines(char *name, char *b, char *e, int match)
{
	char *q;

	if(match == vflag){
		if(nflag)
			for(; b < e && (b = memchr(b, '\n', e - b)) != nil; b++)
				line++;
		return 0;
	}
	for(; b < e; b = q){
		q = (char*)memchr(b, '\n', e - b) + 1;
		line++;
		count++;
		if(sflag || lflag)
			return 1;
		if(cflag)
			continue;
		if(named)
			Bprint(&out, "%s:", name);
		if(nflag)
			Bprint(&out, "%lld:", line);
		Bwrite(&out, b, q - b);
	}
	return 0;
}

static int
find(char *from, char *to, Resub *m)
{
	int r;

	m->sp = from;
	m->ep = to;
	if((r = regexec(prog, buf, m, 1)) < 0)
		sysfatal("out of memory");
	return r;
}

/* the whole lines from b to e: 1 if there's no need to look further */
static int
search(char *name, char *b, char *e)
{
	Resub m;
	char *s, *q;

	while(b < e){
		/* the last newline is left out, or there'd be an empty line after it */
		if(!find(b, e - 1, &m))
			return lines(name, b, e, 0);
		for(s = m.sp; s > b && s[-1] != '\n'; s--)
			;
		q = memchr(m.sp, '\n', e - m.sp);
		if(lines(name, b, s, 0))
			return 1;
		/* [\t-a] takes a newline: such a match may be more than the line's */
		if(lines(name, s, q + 1, m.ep <= q || find(s, q, &m)))
			return 1;
		b = q + 1;
	}
	return 0;
}

static void
grep(int fd, char *name)
{
	char *p;
	usize n, k;
	long r;

	line = count = 0;
	n = 0;
	for(;;){
		if(size - n < Chunk/2){
			if((p = realloc(buf, size + size/2 + Chunk)) == nil)
				sysfatal("%s: a line too long: out of memory", name);
			buf = p;
			size += size/2 + Chunk;
		}
		/* what's found is said before waiting for more */
		Bflush(&out);
		if((r = read(fd, buf + n, size - n - 1)) <= 0)
			break;
		for(k = n + r; k > n && buf[k-1] != '\n'; k--)
			;
		n += r;
		if(k == n - r)
			continue;	/* no line has ended */
		if(search(name, buf, buf + k)){
			n = 0;
			break;
		}
		memmove(buf, buf + k, n - k);
		n -= k;
	}
	if(r < 0){
		fprint(2, "grep: error reading %s: %r\n", name);
		status = "errors";
	}
	if(n > 0){
		buf[n++] = '\n';
		search(name, buf, buf + n);
	}
	if(count != 0)
		found = 1;
	if(sflag)
		return;
	if(lflag){
		if(count != 0)
			Bprint(&out, "%s\n", name);
	}else if(cflag){
		if(named)
			Bprint(&out, "%s:", name);
		Bprint(&out, "%lld\n", count);
	}
}

void
main(int argc, char *argv[])
{
	Dir d;
	int fd;

	ARGBEGIN{
	case 'c':
		cflag = 1;
		break;
	case 'e':
		addpat(EARGF(usage()));
		break;
	case 'h':
		hflag = 1;
		break;
	case 'i':
		iflag = 1;
		break;
	case 'l':
		lflag = 1;
		break;
	case 'n':
		nflag = 1;
		break;
	case 's':
		sflag = 1;
		break;
	case 'v':
		vflag = 1;
		break;
	default:
		usage();
	}ARGEND
	if(pat == nil){
		if(argc == 0)
			usage();
		addpat(*argv++);
		argc--;
	}
	if((prog = iflag ? regcompi(pat) : regcomp(pat)) == nil){
		fprint(2, "grep: %r\n");
		exits("errors");
	}
	Binit(&out, 1, OWRITE);
	named = argc > 1 && !hflag;
	if(argc == 0)
		grep(0, "<stdin>");
	for(; argc > 0 && !(sflag && found); argc--, argv++){
		if((fd = open(*argv, OREAD)) < 0)
			fprint(2, "grep: %s: %r\n", *argv);
		else if(dirfstat(fd, &d) == 0 && (d.mode & DMDIR))
			fprint(2, "grep: %s: is a directory\n", *argv);
		else{
			grep(fd, *argv);
			close(fd);
			continue;
		}
		if(fd >= 0)
			close(fd);
		status = "errors";
	}
	if(Bterm(&out) < 0)
		sysfatal("write error: %r");
	exits(status != nil ? status : found ? nil : "no matches");
}
