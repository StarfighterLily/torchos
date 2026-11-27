#include <u.h>
#include <libc.h>

/*
 * crashfs: the crash test's program on Torch (docs/build.md, "Crash
 * tests"; tools/crashtest.py), run as process 1 (init=/bin/crashfs).
 * /dev/bootargs says what to do:
 *
 *	crash=write crashseed=N crashmax=B
 *				attach the disk's Hearth partition and
 *				change it, op after op, until the machine
 *				is killed, its files holding at most B bytes
 *	crash=check		attach it (replaying its journal), list what's
 *				there, detach it
 *
 * The ops are a sequence made from the seed, and crashtest.py makes the
 * same one (keep the two in step): creates, appends, removes, renames
 * within a directory, and fsyncs, after each of which it prints "synced
 * K", K the ops done. Each op is one system call, so after a crash the
 * file system must be as it was after some K ops, K no less than the
 * last synced. A file's bytes are a pattern of the op that made it, so a
 * block of another file's, or of garbage, shows.
 *
 * The listing is "dir PATH" and "file PATH LENGTH HASH" (FNV-1a of the
 * bytes), then "crash: listed".
 */

enum {
	Nops	= 3000,
	Maxfiles = 200,
	Maxlen	= 400000,
	Chunk	= 70000,
};

typedef struct File File;
struct File {
	char	path[32];
	u32	op;
	u32	len;
};

static char *dirs[] = {"", "a/", "b/"};
static File files[Maxfiles];
static int nfiles;
static u32 seed, next;
static u64 total, maxbytes = 2*1024*1024;
static uchar buf[Chunk];
static char root[] = "#H/main";

static u32
rnd(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return seed;
}

static void
pattern(uchar *p, u32 op, u32 off, u32 n)
{
	char head[16];
	u32 at;

	snprint(head, sizeof head, "op%010u", op);
	for(u32 i = 0; i < n; i++){
		at = off + i;
		p[i] = at < 12 ? head[at] : (uchar)(op*31 + at*7 + (at>>8));
	}
}

static void
must(int ok, char *what, char *path)
{
	if(!ok){
		print("crash: op failed: %s %s: %r\n", what, path);
		exits("op failed");
	}
}

/* the file system's counts of commits and checkpoints, for crashtest.py to say what a run reached */
static void
stats(void)
{
	char s[512], *p, *e;
	long n;
	int fd;

	if((fd = open("#H/main.ctl", OREAD)) < 0)
		return;
	n = read(fd, s, sizeof s - 1);
	close(fd);
	if(n <= 0)
		return;
	s[n] = 0;
	if((p = strstr(s, "# commits")) == nil)
		return;
	if((e = strchr(p, '\n')) != nil)
		*e = 0;
	print("stats %s\n", p + 2);
}

/* op k: one system call, chosen as crashtest.py's model chooses it */
static void
op(u32 k, int fsfd)
{
	char name[64], old[64], *p;
	File *f;
	u32 r, n, i;
	int fd;
	Dir d;

	if(k <= 2){
		snprint(name, sizeof name, "%s/%s", root, k == 1 ? "a" : "b");
		fd = create(name, OREAD, DMDIR|0777);
		must(fd >= 0, "mkdir", name);
		close(fd);
		return;
	}
	r = rnd() % 100;
	if(nfiles == 0 || (r < 25 && nfiles < Maxfiles)){
		f = &files[nfiles++];
		snprint(f->path, sizeof f->path, "%sf%u", dirs[rnd() % 3], next++);
		f->op = k;
		f->len = 0;
		snprint(name, sizeof name, "%s/%s", root, f->path);
		fd = create(name, OWRITE, 0666);
		must(fd >= 0, "create", name);
		close(fd);
		return;
	}
	i = rnd() % nfiles;
	f = &files[i];
	snprint(old, sizeof old, "%s/%s", root, f->path);
	if(r < 60){
		/* in this order: C leaves the order of a % b's operands open, and the model's is fixed */
		n = rnd();
		n = 1 + n % (rnd() % 8 == 0 ? Chunk : 9000);
		if(f->len + n > Maxlen)
			n = Maxlen - f->len;
		if(total + n > maxbytes)
			n = 0;
		fd = open(old, OWRITE);
		must(fd >= 0, "open", old);
		pattern(buf, f->op, f->len, n);
		must(pwrite(fd, buf, n, f->len) == (long)n, "write", old);
		close(fd);
		f->len += n;
		total += n;
	}else if(r < 75){
		must(remove(old) == 0, "remove", old);
		total -= f->len;
		files[i] = files[--nfiles];
	}else if(r < 97){
		p = strrchr(f->path, '/');
		n = p != nil ? p + 1 - f->path : 0;
		snprint(f->path + n, sizeof f->path - n, "f%u", next++);
		nulldir(&d);
		d.name = f->path + n;
		must(dirwstat(old, &d) == 0, "rename", old);
	}else{
		must(fsync(fsfd) == 0, "fsync", root);
		print("synced %u\n", k);
		stats();
	}
}

static void
ctl(char *file, char *msg)
{
	int fd;

	fd = open(file, OWRITE);
	if(fd < 0 || write(fd, msg, strlen(msg)) != (long)strlen(msg)){
		print("crash: %s: %s: %r\n", file, msg);
		exits("ctl");
	}
	close(fd);
}

static u32
fnv(int fd, u32 *len)
{
	u32 h;
	long n;

	h = 2166136261U;
	*len = 0;
	while((n = read(fd, buf, sizeof buf)) > 0){
		for(long i = 0; i < n; i++)
			h = (h ^ buf[i]) * 16777619U;
		*len += n;
	}
	return h;
}

static void
list(void)
{
	char name[64];
	Dir *d;
	long n;
	u32 len, h;
	int fd, f;

	for(int i = 0; i < 3; i++){
		snprint(name, sizeof name, "%s/%s", root, dirs[i]);
		if((fd = open(name, OREAD)) < 0)
			continue;
		if(i > 0)
			print("dir %.1s\n", dirs[i]);
		n = dirread(fd, &d);
		close(fd);
		for(long j = 0; j < n; j++){
			if(d[j].mode & DMDIR)
				continue;
			snprint(name, sizeof name, "%s/%s%s", root, dirs[i], d[j].name);
			if((f = open(name, OREAD)) < 0){
				print("crash: %s: %r\n", name);
				continue;
			}
			h = fnv(f, &len);
			close(f);
			if(len != d[j].length)
				print("crash: %s: read %u bytes of %lld\n", name, len, d[j].length);
			print("file %s%s %u %08x\n", dirs[i], d[j].name, len, h);
		}
		free(d);
	}
	print("crash: listed\n");
}

static char*
arg(char *args, char *key)
{
	static char v[32];
	char *p;
	int n;

	p = strstr(args, key);
	if(p == nil)
		return nil;
	p += strlen(key);
	for(n = 0; n < (int)sizeof v - 1 && p[n] != 0 && p[n] != ' ' && p[n] != '\n'; n++)
		v[n] = p[n];
	v[n] = 0;
	return v;
}

void
main(int argc, char *argv[])
{
	char args[512], *mode, *s;
	int fd, fsfd;
	long n;

	USED(argc);
	USED(argv);
	fd = open("/dev/bootargs", OREAD);
	n = fd >= 0 ? read(fd, args, sizeof args - 1) : -1;
	if(n < 0)
		sysfatal("bootargs: %r");
	args[n] = 0;
	close(fd);
	mode = arg(args, "crash=");
	if(mode == nil)
		sysfatal("no crash= in bootargs");
	ctl("#S/sdV0/ctl", "writable");
	ctl("#H/ctl", "attach main #S/sdV0/hearth");
	if(strcmp(mode, "check") == 0){
		list();
		ctl("#H/ctl", "detach main");
		exits(nil);
	}
	s = arg(args, "crashseed=");
	seed = s != nil ? strtol(s, nil, 10) : 1;
	if(seed == 0)
		seed = 1;
	if((s = arg(args, "crashmax=")) != nil)
		maxbytes = strtol(s, nil, 10);
	fsfd = open(root, OREAD);
	if(fsfd < 0)
		sysfatal("%s: %r", root);
	print("crash: go\n");
	for(u32 k = 1; k <= Nops; k++)
		op(k, fsfd);
	print("crash: done\n");
	for(;;)
		sleep(1000);
}
