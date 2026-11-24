#include <u.h>
#include <libc.h>

/*
 * replay [dir...]: the replay test (docs/build.md, "Replay test"; docs/
 * files.md, "The ctl grammar"). Every control file under each dir (the
 * whole namespace, /, by default), a file named ctl or ending in ctl, is
 * read, written back as it read, and read again: the two reads must be the
 * same. A line starting BAD is a bug. Then, in order, the kinds of file it
 * replayed, numbers in names made N (/proc/N/ctl), so that what it prints
 * is the same on every run. A process that ends meanwhile is passed over.
 */

enum {
	Maxdepth	= 8,		/* a bind can make the namespace a cycle */
	Maxkinds	= 64,
	Bufsize	= 8192,
};

static char *kinds[Maxkinds];
static int nkinds, nbad;
static char a[Bufsize], b[Bufsize];

static void
bad(char *name, char *why)
{
	print("BAD %s: %s\n", name, why);
	nbad++;
}

/* the whole file, ended by a 0, in buf; -1 if it can't be read */
static long
readall(char *name, char *buf)
{
	long n, k;
	int fd;

	if((fd = open(name, OREAD)) < 0)
		return -1;
	for(n = 0; n < Bufsize - 1; n += k)
		if((k = read(fd, buf + n, Bufsize - 1 - n)) <= 0)
			break;
	close(fd);
	if(k < 0)
		return -1;
	buf[n] = 0;
	return n;
}

/* has it gone: the process whose file it was has ended? */
static int
gone(void)
{
	char err[ERRMAX];

	snprint(err, sizeof err, "%r");
	return strcmp(err, "process does not exist") == 0 || strcmp(err, "file does not exist") == 0;
}

/* name with each element that's a number made N */
static void
kind(char *name)
{
	char k[256], *p, *q, *e;
	int digits;

	q = k;
	e = k + sizeof k - 2;
	for(p = name; *p != 0 && q < e; ){
		digits = 0;
		while(p[digits] >= '0' && p[digits] <= '9')
			digits++;
		if(digits > 0 && (p == name || p[-1] == '/') && (p[digits] == '/' || p[digits] == 0)){
			*q++ = 'N';
			p += digits;
			continue;
		}
		*q++ = *p++;
	}
	*q = 0;
	for(int i = 0; i < nkinds; i++)
		if(strcmp(kinds[i], k) == 0)
			return;
	if(nkinds < Maxkinds)
		kinds[nkinds++] = strdup(k);
}

static void
replay(char *name)
{
	char why[ERRMAX+64];
	int fd;
	long n;

	if(readall(name, a) < 0){
		if(!gone()){
			snprint(why, sizeof why, "read: %r");
			bad(name, why);
		}
		return;
	}
	if((fd = open(name, OWRITE)) < 0){
		if(!gone()){
			snprint(why, sizeof why, "open to write: %r");
			bad(name, why);
		}
		return;
	}
	n = strlen(a);
	if(n > 0 && write(fd, a, n) != n){
		close(fd);
		if(!gone()){
			snprint(why, sizeof why, "written back: %r");
			bad(name, why);
		}
		return;
	}
	close(fd);
	if(readall(name, b) < 0){
		if(!gone()){
			snprint(why, sizeof why, "read again: %r");
			bad(name, why);
		}
		return;
	}
	if(strcmp(a, b) != 0){
		bad(name, "read differently after it was written back");
		print("before:\n%safter:\n%s", a, b);
		return;
	}
	kind(name);
}

static int
isctl(char *s)
{
	int n;

	n = strlen(s);
	return n >= 3 && strcmp(s + n - 3, "ctl") == 0;
}

static void
walk(char *dir, int depth)
{
	char path[512];
	Dir *d;
	long n;
	int fd;

	if(depth > Maxdepth)
		return;
	if((fd = open(dir, OREAD)) < 0)
		return;		/* one it may not read, or a process gone */
	n = dirread(fd, &d);
	close(fd);
	if(n < 0)
		return;
	for(long i = 0; i < n; i++){
		snprint(path, sizeof path, "%s%s%s", dir, strcmp(dir, "/") == 0 ? "" : "/", d[i].name);
		if(d[i].mode & DMDIR)
			walk(path, depth + 1);
		else if(isctl(d[i].name))
			replay(path);
	}
	free(d);
}

static int
cmp(const void *x, const void *y)
{
	return strcmp(*(char**)x, *(char**)y);
}

void
main(int argc, char **argv)
{
	if(argc < 2)
		walk("/", 0);
	for(int i = 1; i < argc; i++)
		walk(argv[i], 0);
	qsort(kinds, nkinds, sizeof kinds[0], cmp);
	for(int i = 0; i < nkinds; i++)
		print("%s\n", kinds[i]);
	exits(nbad ? "bad" : nil);
}
