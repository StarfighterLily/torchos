#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * du [-abs] [file...]: how much is in files and directories, in KB (each
 * file's length rounded up), a line for each directory, those inside it
 * first. A name that another hides in a union isn't counted, nor gone into
 * a directory that is one it's in (a bind can make one so).
 */

typedef struct Up Up;
struct Up {
	Up	*up;
	u16	type;
	u32	dev;
	u64	path;
};

static Biobuf out;
static int aflag, bflag, sflag;
static char *status;

static void
fail(char *name)
{
	char err[ERRMAX];

	errstr(err, sizeof err);
	Bflush(&out);
	fprint(2, "du: %s: %s\n", name, err);
	status = "errors";
}

static vlong
size(Dir *d)
{
	return bflag ? d->length : (d->length + 1023)/1024;
}

static void
show(vlong n, char *name)
{
	Bprint(&out, "%lld\t%s\n", n, name);
}

static int
inside(Up *up, Dir *d)
{
	for(; up != nil; up = up->up)
		if(up->type == d->type && up->dev == d->dev && up->path == d->qid.path)
			return 1;
	return 0;
}

static int
cmpname(const void *a, const void *b)
{
	return strcmp(((Dir*)a)->name, ((Dir*)b)->name);
}

/* the total in a directory, its lines shown on the way */
static vlong
du(char *name, Dir *self, Up *up)
{
	Dir *d, m;
	Up me;
	char *s;
	vlong total, k;
	long n;
	int fd;

	me.up = up;
	me.type = self->type;
	me.dev = self->dev;
	me.path = self->qid.path;
	if((fd = open(name, OREAD)) < 0){
		fail(name);
		return 0;
	}
	n = dirread(fd, &d);
	close(fd);
	if(n < 0){
		fail(name);
		return 0;
	}
	qsort(d, n, sizeof d[0], cmpname);
	total = 0;
	for(long i = 0; i < n; i++){
		/* the second of a name is hidden by the first */
		if(i > 0 && strcmp(d[i].name, d[i-1].name) == 0)
			continue;
		s = smprint("%s%s%s", name, strcmp(name, "/") == 0 ? "" : "/", d[i].name);
		if(s == nil)
			sysfatal("out of memory");
		if(d[i].mode & DMDIR){
			/* what the name is may be mounted over what the directory says */
			if(dirstat(s, &m) < 0)
				fail(s);
			else if(!inside(&me, &m)){
				k = du(s, &m, &me);
				if(!sflag)
					show(k, s);
				total += k;
			}
		}else{
			k = size(&d[i]);
			if(aflag && !sflag)
				show(k, s);
			total += k;
		}
		free(s);
	}
	free(d);
	return total;
}

void
main(int argc, char *argv[])
{
	static char *dot[] = { ".", nil };
	Dir d;

	ARGBEGIN{
	case 'a':
		aflag = 1;
		break;
	case 'b':
		bflag = 1;
		break;
	case 's':
		sflag = 1;
		break;
	default:
		fprint(2, "usage: du [-abs] [file...]\n");
		exits("usage");
	}ARGEND
	Binit(&out, 1, OWRITE);
	if(argc == 0)
		argv = dot;
	for(; *argv != nil; argv++){
		if(dirstat(*argv, &d) < 0)
			fail(*argv);
		else if(d.mode & DMDIR)
			show(du(*argv, &d, nil), *argv);
		else
			show(size(&d), *argv);
	}
	Bterm(&out);
	exits(status);
}
