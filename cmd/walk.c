#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * walk [-dfx] [-n [min,]max] [-e fmt] [name...]: the names of files, and
 * of everything in directories, one a line (9front's). -d only
 * directories, -f only what isn't, -x only what can be run. -n how deep:
 * the names given are at 0. -e what to print of each, a letter a field.
 * A directory that is one it's in (a bind can make one so) isn't gone
 * into again.
 */

typedef struct Up Up;
struct Up {
	Up	*up;
	u16	type;
	u32	dev;
	u64	path;
};

static Biobuf out;
static int dflag, fflag, xflag;
static long mindepth, maxdepth = 1L<<30;
static char *fmt = "p";
static char *status;

static void
fail(char *name)
{
	char err[ERRMAX];

	errstr(err, sizeof err);
	Bflush(&out);
	fprint(2, "walk: %s: %s\n", name, err);
	status = "errors";
}

static noreturn void
usage(void)
{
	fprint(2, "usage: walk [-dfx] [-n [min,]max] [-e fmt] [name...]\n");
	exits("usage");
}

static int
cmpname(const void *a, const void *b)
{
	return strcmp(((Dir*)a)->name, ((Dir*)b)->name);
}

static void
mode(u32 m)
{
	Bprint(&out, "%c", m & DMDIR ? 'd' : m & DMAPPEND ? 'a' : m & DMEXCL ? 'l' : '-');
	for(int i = 6; i >= 0; i -= 3)
		Bprint(&out, "%c%c%c", m>>i & 4 ? 'r' : '-', m>>i & 2 ? 'w' : '-', m>>i & 1 ? 'x' : '-');
}

static void
field(int c, Dir *d, char *path)
{
	char *p;

	switch(c){
	case 'U':
		Bprint(&out, "%s", d->uid);
		break;
	case 'G':
		Bprint(&out, "%s", d->gid);
		break;
	case 'M':
		Bprint(&out, "%s", d->muid);
		break;
	case 'a':
		Bprint(&out, "%u", d->atime);
		break;
	case 'm':
		Bprint(&out, "%u", d->mtime);
		break;
	case 'n':
		p = strrchr(path, '/');
		Bprint(&out, "%s", p != nil && p[1] != 0 ? p+1 : path);
		break;
	case 'p':
		Bprint(&out, "%s", path);
		break;
	case 'q':
		Bprint(&out, "%016llx.%u.%02x", d->qid.path, d->qid.vers, d->qid.type);
		break;
	case 's':
		Bprint(&out, "%lld", d->length);
		break;
	case 'x':
		mode(d->mode);
		break;
	case 'D':
		Bprint(&out, "%c.%u", d->type != 0 ? d->type : '?', d->dev);
		break;
	}
}

static void
show(Dir *d, char *path, long depth)
{
	int isdir;

	isdir = (d->mode & DMDIR) != 0;
	if(depth < mindepth || depth > maxdepth || (dflag && !isdir) || (fflag && isdir) || (xflag && !(d->mode & 0111)))
		return;
	for(char *f = fmt; *f != 0; f++){
		if(f != fmt)
			Bputc(&out, ' ');
		field(*f, d, path);
	}
	Bputc(&out, '\n');
}

static void
walk(char *name, Dir *self, Up *up, long depth)
{
	Dir *d, m;
	Up me;
	char *s;
	long n;
	int fd;

	/* self's strings are the next dirstat's to write over */
	me.up = up;
	me.type = self->type;
	me.dev = self->dev;
	me.path = self->qid.path;
	for(Up *u = up; u != nil; u = u->up)
		if(u->type == me.type && u->dev == me.dev && u->path == me.path)
			return;
	show(self, name, depth);
	if(depth >= maxdepth)
		return;
	if((fd = open(name, OREAD)) < 0){
		fail(name);
		return;
	}
	n = dirread(fd, &d);
	close(fd);
	if(n < 0){
		fail(name);
		return;
	}
	qsort(d, n, sizeof d[0], cmpname);
	for(long i = 0; i < n; i++){
		/* the second of a name is hidden by the first */
		if(i > 0 && strcmp(d[i].name, d[i-1].name) == 0)
			continue;
		s = smprint("%s%s%s", name, strcmp(name, "/") == 0 ? "" : "/", d[i].name);
		if(s == nil)
			sysfatal("out of memory");
		if(!(d[i].mode & DMDIR))
			show(&d[i], s, depth + 1);
		else if(dirstat(s, &m) < 0)	/* what the name is may be mounted over what the directory says */
			fail(s);
		else
			walk(s, &m, &me, depth + 1);
		free(s);
	}
	free(d);
}

void
main(int argc, char *argv[])
{
	static char *dot[] = { ".", nil };
	char *s;
	Dir d;

	ARGBEGIN{
	case 'd':
		dflag = 1;
		break;
	case 'f':
		fflag = 1;
		break;
	case 'x':
		xflag = 1;
		break;
	case 'n':
		s = EARGF(usage());
		maxdepth = strtol(s, &s, 10);
		if(*s == ','){
			mindepth = maxdepth;
			maxdepth = s[1] != 0 ? strtol(s+1, &s, 10) : 1L<<30;
			if(*s == ',')
				s++;
		}
		if(*s != 0)
			usage();
		break;
	case 'e':
		fmt = EARGF(usage());
		for(s = fmt; *s != 0; s++)
			if(strchr("UGMamnpqsxD", *s) == nil)
				usage();
		break;
	default:
		usage();
	}ARGEND
	Binit(&out, 1, OWRITE);
	if(argc == 0)
		argv = dot;
	for(; *argv != nil; argv++){
		if(dirstat(*argv, &d) < 0)
			fail(*argv);
		else if(d.mode & DMDIR)
			walk(*argv, &d, nil, 0);
		else
			show(&d, *argv, 0);
	}
	Bterm(&out);
	exits(status);
}
