#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * ls [-dlp] [name...]: names in order; a directory named is listed
 * (under its name, if there are others), unless -d. A directory's own
 * entries end in / as on Flare. -l is Torch's long form: one owner, so
 * one set of permissions (after d, a for append only, l for exclusive
 * use, or -), then the device letter, the length, the date
 * written and the name. -p prints only the last element of each name.
 */

static int dflag, lflag, pflag;
static Biobuf out;
static char *status;

/* say what went wrong with a name, after what's been listed so far */
static void
oops(char *name)
{
	char err[ERRMAX];

	errstr(err, sizeof err);
	Bflush(&out);
	fprint(2, "ls: %s: %s\n", name, err);
	status = "errors";
}

static int
cmpname(const void *a, const void *b)
{
	return strcmp(((Dir*)a)->name, ((Dir*)b)->name);
}

static char*
basename(char *s)
{
	char *p;

	p = strrchr(s, '/');
	return p != nil && p[1] != 0 ? p + 1 : s;
}

/* Plan 9's first letter: a directory, append only, exclusive use, or a plain file */
static int
kind(u32 mode)
{
	if(mode & DMDIR)
		return 'd';
	if(mode & DMAPPEND)
		return 'a';
	if(mode & DMEXCL)
		return 'l';
	return '-';
}

static void
entry(Dir *d, char *name)
{
	Tm *tm;
	int isdir;

	isdir = (d->mode & DMDIR) != 0;
	if(pflag)
		name = basename(name);
	if(lflag){
		tm = gmtime(d->mtime);
		Bprint(&out, "%c%c%c%c %c %8lld %04d-%02d-%02d %02d:%02d ", kind(d->mode),
			d->mode & 0400 ? 'r' : '-', d->mode & 0200 ? 'w' : '-', d->mode & 0100 ? 'x' : '-',
			d->type != 0 ? d->type : '?', d->length, tm->year, tm->mon + 1, tm->mday, tm->hour, tm->min);
	}
	Bprint(&out, "%s%s\n", name, isdir && !lflag && strcmp(name, "/") != 0 ? "/" : "");
}

static void
lsdir(char *name)
{
	Dir *d;
	long n, i;
	int fd;

	if((fd = open(name, OREAD)) < 0){
		oops(name);
		return;
	}
	n = dirread(fd, &d);
	close(fd);
	if(n < 0){
		oops(name);
		return;
	}
	qsort(d, n, sizeof d[0], cmpname);
	for(i = 0; i < n; i++)
		entry(&d[i], d[i].name);
	free(d);
}

void
main(int argc, char *argv[])
{
	Dir d;
	int i, many;

	ARGBEGIN{
	case 'd':
		dflag = 1;
		break;
	case 'l':
		lflag = 1;
		break;
	case 'p':
		pflag = 1;
		break;
	default:
		fprint(2, "usage: ls [-dlp] [name...]\n");
		exits("usage");
	}ARGEND
	Binit(&out, 1, OWRITE);
	if(argc == 0){
		if(dflag){
			if(dirstat(".", &d) < 0)
				sysfatal(".: %r");
			entry(&d, ".");
		}else
			lsdir(".");
		Bterm(&out);
		exits(status);
	}
	/* files first, then each directory under its name, as Plan 9's does it */
	many = argc > 1;
	for(i = 0; i < argc; i++){
		if(dirstat(argv[i], &d) < 0){
			oops(argv[i]);
			argv[i] = nil;
			continue;
		}
		if(dflag || !(d.mode & DMDIR)){
			entry(&d, argv[i]);
			argv[i] = nil;
		}
	}
	for(i = 0; i < argc; i++){
		if(argv[i] == nil)
			continue;
		if(many)
			Bprint(&out, "%s:\n", argv[i]);
		lsdir(argv[i]);
	}
	Bterm(&out);
	exits(status);
}
