#include <u.h>
#include <libc.h>

/*
 * fcalls dir: the file calls on a file system that keeps files (a
 * Hearth tree, #H), what rc can't reach: a directory read a few records
 * at a time while its entries are removed (inline, and in blocks), a
 * read at an offset a listing never left off at, a wstat refused part
 * way through its fields (nothing changed), fsync, a stat of an open
 * file whose directory is gone too. Flare's fcalls was the start of
 * its os_files session; this is the native one's start. Everything
 * printed is the same on every run; a line starting BAD is a bug.
 */

static char *dir;
static int bad;

static void
fail(char *fmt, ...)
{
	char buf[256];
	va_list ap;

	va_start(ap, fmt);
	vsnprint(buf, sizeof buf, fmt, ap);
	va_end(ap);
	print("BAD %s\n", buf);
	bad++;
}

static char*
path(char *fmt, ...)
{
	static char buf[4][128];
	static int k;
	char *p;
	va_list ap;
	int n;

	p = buf[k++ % 4];
	n = snprint(p, 128, "%s/", dir);
	va_start(ap, fmt);
	vsnprint(p + n, 128 - n, fmt, ap);
	va_end(ap);
	return p;
}

static void
mkfile(char *name, char *data, u32 perm)
{
	int fd;

	if((fd = create(name, OWRITE, perm)) < 0){
		fail("create %s: %r", name);
		return;
	}
	if(data != nil && write(fd, data, strlen(data)) != (long)strlen(data))
		fail("write %s: %r", name);
	close(fd);
}

/*
 * n files in d; the directory read a record or two at a time, and after
 * each read the next few names removed. Every name not removed must be
 * seen once, none twice, and the read never fail.
 */
static void
readwhileremoving(char *d, int n)
{
	static uchar buf[200];	/* a record or two: each is about 60 bytes */
	char strs[1024];		/* a record's strings */
	char *seen;
	int fd, nseen, gone, i, k;
	long r, at;
	Dir e;

	seen = mallocz(n, 1);
	if(seen == nil)
		sysfatal("out of memory");
	if((fd = create(d, OREAD, DMDIR|0777)) < 0){
		fail("mkdir %s: %r", d);
		return;
	}
	close(fd);
	for(i = 0; i < n; i++)
		mkfile(smprint("%s/%03d", d, i), nil, 0666);
	if((fd = open(d, OREAD)) < 0){
		fail("open %s: %r", d);
		return;
	}
	nseen = gone = 0;
	for(;;){
		r = read(fd, buf, sizeof buf);
		if(r < 0){
			fail("read %s: %r", d);
			break;
		}
		if(r == 0)
			break;
		for(at = 0; at < r; at += 2 + (buf[at] | buf[at+1] << 8)){
			if(convM2D(buf + at, r - at, &e, strs) <= 0){
				fail("%s: a malformed record", d);
				break;
			}
			k = atoi(e.name);
			if(k < 0 || k >= n || seen[k] == 1)
				fail("%s: %s seen twice, or never made", d, e.name);
			else if(seen[k] == 2)
				fail("%s: %s seen after it was removed", d, e.name);
			else{
				seen[k] = 1;
				nseen++;
			}
		}
		/* remove the two lowest not yet seen: around where the next read starts */
		for(i = 0, k = 0; i < n && k < 2; i++)
			if(seen[i] == 0){
				if(remove(smprint("%s/%03d", d, i)) < 0)
					fail("remove %03d: %r", i);
				seen[i] = 2;
				gone++;
				k++;
			}
	}
	close(fd);
	if(nseen + gone != n)
		fail("%s: %d seen and %d removed of %d", d, nseen, gone, n);
	print("%s: read while removing: %s\n", d + strlen(dir) + 1, nseen + gone == n ? "every name once" : "names lost");
	for(i = 0; i < n; i++)
		if(seen[i] == 1)
			remove(smprint("%s/%03d", d, i));
	if(remove(d) < 0)
		fail("rmdir %s: %r", d);
	free(seen);
}

static void
badoffset(void)
{
	uchar buf[512];
	int fd;

	mkfile(path("entry"), nil, 0666);	/* something to list: 0 bytes would be the end */
	if((fd = open(dir, OREAD)) < 0){
		fail("open %s: %r", dir);
		return;
	}
	if(read(fd, buf, sizeof buf) <= 0)
		fail("read %s: none", dir);
	if(pread(fd, buf, sizeof buf, 3) >= 0)
		fail("a directory read at offset 3 worked");
	else
		print("directory read at offset 3: %r\n");
	if(pread(fd, buf, sizeof buf, 0) <= 0)
		fail("a directory read from 0 again gave nothing");
	close(fd);
	remove(path("entry"));
}

static void
wstatrefused(void)
{
	Dir d, *e;

	e = &d;
	mkfile(path("ro"), "x", 0444);
	nulldir(&d);
	d.name = "renamed";
	d.length = 0;
	if(dirwstat(path("ro"), &d) >= 0)
		fail("a wstat of name and length on a read-only file worked");
	else
		print("wstat of name and length on a 0444 file: %r\n");
	if(dirstat(path("ro"), e) < 0)
		fail("ro is gone after a refused wstat: %r");
	else if(e->length != 1)
		fail("ro's length is %lld after a refused wstat", e->length);
	if(dirstat(path("renamed"), &d) == 0)
		fail("renamed after a refused wstat");
	print("refused wstat: nothing changed\n");
	nulldir(&d);
	d.mode = DMDIR|0777;
	if(dirwstat(path("ro"), &d) >= 0)
		fail("a file made a directory by wstat");
	else
		print("wstat making a file a directory: %r\n");
	nulldir(&d);
	d.uid = "someone";
	if(dirwstat(path("ro"), &d) >= 0)
		fail("a file given another owner");
	else
		print("wstat of another owner: %r\n");
	remove(path("ro"));
}

static void
syncs(void)
{
	int fd;

	mkfile(path("s"), "data", 0666);
	if((fd = open(path("s"), OREAD)) < 0){
		fail("open s: %r");
		return;
	}
	if(fsync(fd) < 0)
		fail("fsync on Hearth: %r");
	else
		print("fsync on Hearth: ok\n");
	close(fd);
	remove(path("s"));
	if((fd = open("#R/lib/motd", OREAD)) < 0){
		fail("open #R/lib/motd: %r");
		return;
	}
	if(fsync(fd) >= 0)
		fail("fsync on the boot image worked");
	else
		print("fsync on the boot image: %r\n");
	close(fd);
}

static void
orphan(void)
{
	int fd, dfd;
	Dir d;

	if((dfd = create(path("od"), OREAD, DMDIR|0777)) < 0){
		fail("mkdir od: %r");
		return;
	}
	close(dfd);
	mkfile(path("od/f"), "orphan", 0666);
	if((fd = open(path("od/f"), ORDWR)) < 0){
		fail("open od/f: %r");
		return;
	}
	if(remove(path("od/f")) < 0 || remove(path("od")) < 0)
		fail("remove od/f and od: %r");
	if(dirfstat(fd, &d) < 0)
		fail("fstat of a file removed with its directory: %r");
	else
		print("fstat of a file removed with its directory: %s, %lld bytes\n", d.name, d.length);
	if(write(fd, " still", 6) != 6)
		fail("write to a removed file: %r");
	close(fd);
}

void
main(int argc, char *argv[])
{
	ARGBEGIN{
	default:
		goto Usage;
	}ARGEND
	if(argc != 1)
		goto Usage;
	dir = argv[0];
	readwhileremoving(path("small"), 3);
	readwhileremoving(path("large"), 120);
	badoffset();
	wstatrefused();
	syncs();
	orphan();
	print("fcalls: %d bad\n", bad);
	exits(bad ? "bad" : nil);
Usage:
	fprint(2, "usage: fcalls dir\n");
	exits("usage");
}
