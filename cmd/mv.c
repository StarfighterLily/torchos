#include <u.h>
#include <libc.h>

/*
 * mv from to, mv from... dir: move files (Plan 9's). Within a directory
 * it's a rename (a wstat of the name), which takes the place of a file
 * there of that name; to another directory a file is copied, with its
 * permissions and time written, and the original removed. A directory
 * moves only within its own directory.
 */

enum {
	Bufsize	= 64*1024,
};

static char *status;

static void
fail(char *name)
{
	fprint(2, "mv: %s: %r\n", name);
	status = "errors";
}

/* the directory name is in, made anew */
static char*
dirname(char *name)
{
	char *s, *p;

	s = strdup(name);
	if(s == nil)
		sysfatal("out of memory");
	p = strrchr(s, '/');
	if(p == nil)
		return strcpy(s, ".");
	if(p == s)
		p++;
	*p = 0;
	return s;
}

static char*
basename(char *name)
{
	char *p;

	p = strrchr(name, '/');
	return p != nil ? p+1 : name;
}

static int
samefile(Dir *a, Dir *b)
{
	return a->type == b->type && a->dev == b->dev && a->qid.path == b->qid.path;
}

static int
samedir(char *a, char *b)
{
	char *da, *db;
	Dir d;
	u16 type;
	u32 dev;
	u64 path;
	int r;

	da = dirname(a);
	db = dirname(b);
	r = 0;
	if(dirstat(da, &d) == 0){
		type = d.type;
		dev = d.dev;
		path = d.qid.path;
		if(dirstat(db, &d) == 0)
			r = d.type == type && d.dev == dev && d.qid.path == path;
	}
	free(da);
	free(db);
	return r;
}

static int
copy(char *from, char *to, Dir *d)
{
	char *buf;
	int in, out;
	long n;
	Dir nd;

	if((in = open(from, OREAD)) < 0){
		fail(from);
		return -1;
	}
	if((out = create(to, OWRITE, d->mode & 0777)) < 0){
		fail(to);
		close(in);
		return -1;
	}
	buf = malloc(Bufsize);
	if(buf == nil)
		sysfatal("out of memory");
	while((n = read(in, buf, Bufsize)) > 0)
		if(write(out, buf, n) != n){
			fail(to);
			goto Bad;
		}
	if(n < 0){
		fail(from);
		goto Bad;
	}
	nulldir(&nd);
	nd.mode = d->mode & ~DMDIR;
	nd.mtime = d->mtime;
	if(dirfwstat(out, &nd) < 0){
		fail(to);
		goto Bad;
	}
	free(buf);
	close(in);
	close(out);
	return 0;
Bad:
	free(buf);
	close(in);
	close(out);
	remove(to);
	return -1;
}

static void
move(char *from, char *to)
{
	Dir d, td, nd;
	char *name;

	if(dirstat(from, &d) < 0){
		fail(from);
		return;
	}
	if(samedir(from, to)){
		name = basename(to);
		if(strcmp(basename(from), name) == 0)
			return;
		/* the same file is there, not another to take the place of, where names' case doesn't count (fatfs) */
		if(dirstat(to, &td) == 0 && !samefile(&d, &td) && remove(to) < 0){
			fail(to);
			return;
		}
		nulldir(&nd);
		nd.name = name;
		if(dirwstat(from, &nd) < 0)
			fail(from);
		return;
	}
	if(d.mode & DMDIR){
		fprint(2, "mv: %s: a directory moves only within its own\n", from);
		status = "errors";
		return;
	}
	if(dirstat(to, &td) == 0){
		if(samefile(&d, &td)){
			fprint(2, "mv: %s and %s are the same file\n", from, to);
			status = "errors";
			return;
		}
		if(remove(to) < 0){
			fail(to);
			return;
		}
	}
	if(copy(from, to, &d) == 0 && remove(from) < 0)
		fail(from);
}

void
main(int argc, char *argv[])
{
	char *to;
	Dir d;

	ARGBEGIN{
	default:
		goto Usage;
	}ARGEND
	if(argc < 2)
		goto Usage;
	if(dirstat(argv[argc-1], &d) == 0 && (d.mode & DMDIR)){
		for(int i = 0; i < argc-1; i++){
			to = smprint("%s/%s", argv[argc-1], basename(argv[i]));
			if(to == nil)
				sysfatal("out of memory");
			move(argv[i], to);
			free(to);
		}
	}else if(argc == 2)
		move(argv[0], argv[1]);
	else
		goto Usage;
	exits(status);
Usage:
	fprint(2, "usage: mv from to, or mv from... dir\n");
	exits("usage");
}
