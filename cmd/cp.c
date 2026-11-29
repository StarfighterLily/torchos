#include <u.h>
#include <libc.h>

/*
 * cp [-rx] from to, cp [-rx] from... dir: copies of files, with their
 * permissions. -r copies a directory and everything in it; -x keeps the
 * times written too. A file isn't copied onto itself, nor a directory
 * into itself.
 */

enum {
	Bufsize	= 64*1024,
};

typedef struct Id Id;
struct Id {
	u16	type;
	u32	dev;
	u64	path;
};

static int rflag, xflag;
static char *status;
static char buf[Bufsize];

static int	copy(char*, char*);

static void
fail(char *name)
{
	fprint(2, "cp: %s: %r\n", name);
	status = "errors";
}

static void
refuse(char *name, char *why)
{
	fprint(2, "cp: %s: %s\n", name, why);
	status = "errors";
}

static char*
join(char *dir, char *name)
{
	char *s;

	s = smprint("%s%s%s", dir, dir[0] != 0 && dir[strlen(dir)-1] == '/' ? "" : "/", name);
	if(s == nil)
		sysfatal("out of memory");
	return s;
}

/* a name's last element; "dir/" is dir's */
static char*
basename(char *name)
{
	char *s, *p;

	s = strdup(name);
	if(s == nil)
		sysfatal("out of memory");
	while((p = strrchr(s, '/')) != nil && p[1] == 0 && p != s)
		*p = 0;
	if(p != nil && p[1] != 0)
		memmove(s, p+1, strlen(p+1) + 1);
	return s;
}

static Id
id(Dir *d)
{
	Id i;

	i.type = d->type;
	i.dev = d->dev;
	i.path = d->qid.path;
	return i;
}

static int
sameid(Id a, Id b)
{
	return a.type == b.type && a.dev == b.dev && a.path == b.path;
}

/* the copy's time, and its permissions when it's only now to be as the original */
static int
finish(int fd, char *to, u32 mode, int chmod, u32 mtime)
{
	Dir d;

	nulldir(&d);
	if(chmod)
		d.mode = mode;
	if(xflag)
		d.mtime = mtime;
	if((chmod || xflag) && dirfwstat(fd, &d) < 0){
		fail(to);
		return -1;
	}
	return 0;
}

static int
copyfile(char *from, char *to, Dir *d)
{
	Dir td;
	u32 mode, mtime;
	int in, out, r, was;
	long n;

	mode = d->mode & 0777;
	mtime = d->mtime;
	was = dirstat(to, &td) == 0;
	if(was && sameid(id(d), id(&td))){
		refuse(to, "is the same file");
		return -1;
	}
	if((in = open(from, OREAD)) < 0){
		fail(from);
		return -1;
	}
	if((out = create(to, OWRITE, mode)) < 0){
		fail(to);
		close(in);
		return -1;
	}
	r = 0;
	while((n = read(in, buf, sizeof buf)) > 0)
		if(write(out, buf, n) != n){
			fail(to);
			r = -1;
			break;
		}
	if(n < 0){
		fail(from);
		r = -1;
	}
	if(r == 0)
		r = finish(out, to, mode, xflag && was, mtime);
	close(in);
	close(out);
	return r;
}

/* whether to, or a directory it's in, is the directory i */
static int
within(char *to, Id i)
{
	char *s, *t, *p;
	Dir d;
	Id was;
	int r;

	r = 0;
	if((s = smprint("%s", to[0] != 0 ? to : ".")) == nil)
		sysfatal("out of memory");
	/* what isn't there yet is in what is */
	while(dirstat(s, &d) < 0){
		if((p = strrchr(s, '/')) == nil)
			strcpy(s, ".");
		else if(p == s)
			p[1] = 0;
		else
			*p = 0;
	}
	for(;;){
		if(sameid(id(&d), i)){
			r = 1;
			break;
		}
		t = join(s, "..");
		free(s);
		s = t;
		was = id(&d);
		if(dirstat(s, &d) < 0 || sameid(id(&d), was))
			break;
	}
	free(s);
	return r;
}

static int
copydir(char *from, char *to, Dir *d)
{
	Dir td, *e;
	char *f, *t;
	u32 mode, mtime;
	int fd, r, made;
	long n;

	mode = d->mode;
	mtime = d->mtime;
	made = 0;
	if(dirstat(to, &td) < 0){
		/* writable till it's full */
		if((fd = create(to, OREAD, DMDIR | 0700 | (mode & 0777))) < 0){
			fail(to);
			return -1;
		}
		close(fd);
		made = 1;
	}else if(!(td.mode & DMDIR)){
		refuse(to, "not a directory");
		return -1;
	}
	if((fd = open(from, OREAD)) < 0){
		fail(from);
		return -1;
	}
	n = dirread(fd, &e);
	close(fd);
	if(n < 0){
		fail(from);
		return -1;
	}
	r = 0;
	for(long i = 0; i < n; i++){
		f = join(from, e[i].name);
		t = join(to, e[i].name);
		if(copy(f, t) < 0)
			r = -1;
		free(f);
		free(t);
	}
	free(e);
	if((fd = open(to, OREAD)) < 0){
		fail(to);
		return -1;
	}
	if(finish(fd, to, mode, made || xflag, mtime) < 0)
		r = -1;
	close(fd);
	return r;
}

static int
copy(char *from, char *to)
{
	Dir d;

	if(dirstat(from, &d) < 0){
		fail(from);
		return -1;
	}
	if(!(d.mode & DMDIR))
		return copyfile(from, to, &d);
	if(!rflag){
		refuse(from, "is a directory");
		return -1;
	}
	if(within(to, id(&d))){
		refuse(from, "can't be copied into itself");
		return -1;
	}
	return copydir(from, to, &d);
}

static noreturn void
usage(void)
{
	fprint(2, "usage: cp [-rx] from to, or cp [-rx] from... dir\n");
	exits("usage");
}

void
main(int argc, char *argv[])
{
	char *last, *to, *base;
	Dir d;
	int todir;

	ARGBEGIN{
	case 'r':
		rflag = 1;
		break;
	case 'x':
		xflag = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc < 2)
		usage();
	last = argv[argc-1];
	todir = dirstat(last, &d) == 0 && (d.mode & DMDIR);
	if(argc > 2 && !todir){
		fprint(2, "cp: %s: not a directory\n", last);
		exits("usage");
	}
	for(int i = 0; i < argc-1; i++){
		if(!todir){
			copy(argv[i], last);
			continue;
		}
		base = basename(argv[i]);
		to = join(last, base);
		copy(argv[i], to);
		free(to);
		free(base);
	}
	exits(status);
}
