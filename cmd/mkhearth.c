/*
 * mkhearth: make a Hearth file system in a file or partition
 * (docs/storage.md, "Tools"; mkhearth(8)). Hearth's own code
 * (kernel/port/hearth/) built for user mode, as the host's
 * tools/hearth/mkhearth.c is for the host.
 *
 *	mkhearth [-s size] [-o offset] [-n name] [-u uuid] [-r tar|dir] file
 */
#include "hearthsys.h"		/* u.h and libc.h first */
#include "hearth.h"

enum {
	Tarblk	= 512,
};

static Hfs *fs;

static noreturn void
usage(void)
{
	fprint(2, "usage: mkhearth [-s size] [-o offset] [-n name] [-u uuid] [-r tar|dir] file\n");
	exits("usage");
}

static noreturn void
fail(char *what, char *why)
{
	fprint(2, "mkhearth: %s: %s\n", what, why);
	exits("errors");
}

/* a system call's failure: why is the error string */
static noreturn void
sysfail(char *what)
{
	fprint(2, "mkhearth: %s: %r\n", what);
	exits("errors");
}

static u64
size(char *s)
{
	char *e;
	u64 n;

	n = 0;
	for(e = s; *e >= '0' && *e <= '9'; e++)
		n = n*10 + (*e - '0');
	if(e == s)
		usage();
	switch(*e){
	case 'k': case 'K': n *= 1024; e++; break;
	case 'm': case 'M': n *= 1024*1024; e++; break;
	case 'g': case 'G': n *= 1024*1024*1024; e++; break;
	}
	if(*e != 0 || n == 0)
		usage();
	return n;
}

static int
hexval(int c)
{
	if(c >= '0' && c <= '9')
		return c - '0';
	if(c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if(c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static void
parseuuid(char *s, uchar *u)
{
	int n, h, l;

	for(n = 0; n < 16; n++){
		while(*s == '-')
			s++;
		if((h = hexval(s[0])) < 0 || (l = hexval(s[1])) < 0)
			usage();
		u[n] = h<<4 | l;
		s += 2;
	}
	if(*s != 0)
		usage();
}

/*
 * A random UUID, version 4, from the clock's nanoseconds and the cycle
 * counter's (Torch has no random device yet): two file systems made by
 * one machine differ.
 */
static void
randuuid(uchar *u)
{
	u64 x;
	int i;

	x = (u64)nsec() * 6364136223846793005ULL ^ _tos->ucycles ^ _tos->kcycles ^ (u64)getpid() << 32;
	for(i = 0; i < 16; i++){
		x ^= x << 13;
		x ^= x >> 7;
		x ^= x << 17;
		u[i] = x >> 24;
	}
	u[6] = (u[6] & 0x0F) | 0x40;
	u[8] = (u[8] & 0x3F) | 0x80;
}

static void
add(char *path, int isdir, u32 mode, u64 mtime, char *owner, uchar *data, u64 len)
{
	if(waserror())
		fail(path, herrstr());
	hfill(fs, path, isdir, mode, mtime, owner, data, len);
	poperror();
}

static int
readn(int fd, void *buf, u64 n)
{
	u64 got;
	long r;

	for(got = 0; got < n; got += r){
		r = read(fd, (uchar*)buf + got, n - got > 128*1024 ? 128*1024 : n - got);
		if(r <= 0)
			return -1;
	}
	return 0;
}

static u64
octal(uchar *p, int n)
{
	u64 v;

	v = 0;
	for(; n > 0 && (*p == ' ' || *p == 0); p++, n--)
		;
	for(; n > 0 && *p >= '0' && *p <= '7'; p++, n--)
		v = v*8 + (*p - '0');
	return v;
}

/* A ustar archive's files and directories, with its modes, times and owners. */
static void
fromtar(char *file)
{
	uchar h[Tarblk], *data;
	char path[260], owner[33];
	u64 len, pad;
	int fd, type;

	fd = open(file, OREAD);
	if(fd < 0)
		sysfail(file);
	while(readn(fd, h, Tarblk) == 0){
		if(h[0] == 0)
			break;
		if(memcmp(h+257, "ustar", 5) != 0)
			fail(file, "not a ustar archive");
		path[0] = 0;
		if(h[345] != 0)
			snprint(path, sizeof path, "%.155s/", (char*)h+345);
		snprint(path + strlen(path), sizeof path - strlen(path), "%.100s", (char*)h);
		snprint(owner, sizeof owner, "%.32s", (char*)h+265);
		len = octal(h+124, 12);
		type = h[156];
		if(type == '0' || type == 0){
			pad = (Tarblk - len%Tarblk) % Tarblk;
			data = malloc(len + pad + 1);
			if(data == nil)
				fail(path, "out of memory");
			if(readn(fd, data, len + pad) < 0)
				fail(file, "short archive");
			add(path, 0, octal(h+100, 8), octal(h+136, 12), owner, data, len);
			free(data);
		}else if(type == '5')
			add(path, 1, octal(h+100, 8), octal(h+136, 12), owner, nil, 0);
		else
			fail(path, "only files and directories go in a hearth file system");
	}
	close(fd);
}

/* A directory's tree, with its modes, times and owners. */
static void
fromdir(char *top, char *rel)
{
	Dir *d;
	long n, i;
	int fd, f;
	char *dir, *host, *path;
	uchar *data;

	dir = smprint("%s/%s", top, rel);
	if(dir == nil)
		fail(top, "out of memory");
	fd = open(dir, OREAD);
	if(fd < 0)
		sysfail(dir);
	while((n = dirread(fd, &d)) > 0){
		for(i = 0; i < n; i++){
			path = smprint("%s%s%s", rel, rel[0] ? "/" : "", d[i].name);
			host = smprint("%s/%s", top, path);
			if(path == nil || host == nil)
				fail(top, "out of memory");
			if(d[i].mode & DMDIR){
				add(path, 1, d[i].mode, d[i].mtime, d[i].uid, nil, 0);
				fromdir(top, path);
				/* again: what was made in it changed its time */
				add(path, 1, d[i].mode, d[i].mtime, d[i].uid, nil, 0);
			}else{
				data = malloc(d[i].length + 1);
				if(data == nil)
					fail(host, "out of memory");
				f = open(host, OREAD);
				if(f < 0 || readn(f, data, d[i].length) < 0)
					sysfail(host);
				close(f);
				add(path, 0, d[i].mode, d[i].mtime, d[i].uid, data, d[i].length);
				free(data);
			}
			free(path);
			free(host);
		}
		free(d);
	}
	if(n < 0)
		sysfail(dir);
	close(fd);
	free(dir);
}

void
main(int argc, char **argv)
{
	char *name, *root, *file;
	u64 sz, base, most;
	uchar uuid[16];
	int haveuuid, fd;
	Bdev *dev;
	Dir d;

	name = "torch";
	root = nil;
	sz = 0;
	base = 0;
	haveuuid = 0;
	ARGBEGIN{
	case 's': sz = size(EARGF(usage())); break;
	case 'o': base = size(EARGF(usage())); break;
	case 'n': name = EARGF(usage()); break;
	case 'u': parseuuid(EARGF(usage()), uuid); haveuuid = 1; break;
	case 'r': root = EARGF(usage()); break;
	default: usage();
	}ARGEND
	if(argc != 1)
		usage();
	file = argv[0];
	if(!haveuuid)
		randuuid(uuid);

	/* -s: a file made that size, or a partition used that far; with -o, part of what's there */
	fd = -1;
	if(sz != 0 && base == 0)
		fd = create(file, ORDWR, 0666);
	if(fd < 0)
		fd = open(file, ORDWR);
	if(fd < 0)
		sysfail(file);
	if(dirfstat(fd, &d) < 0)
		sysfail(file);
	most = (u64)d.length > base ? d.length - base : 0;
	if(sz == 0 || ((most > 0 || base > 0) && most < sz))
		sz = most;
	dev = bdevopen(fd, base, sz / Hbsize);
	if(dev == nil)
		fail(file, "out of memory");
	if(waserror())
		fail(file, herrstr());
	hformat(dev, dev->nblock, name, uuid);
	fs = hmount(dev, 0);
	poperror();
	if(root != nil){
		if(dirstat(root, &d) < 0)
			sysfail(root);
		if(d.mode & DMDIR)
			fromdir(root, "");
		else
			fromtar(root);
	}
	if(waserror())
		fail(file, herrstr());
	hunmount(fs);
	bdevclose(dev);
	poperror();
	close(fd);
	exits(nil);
}
