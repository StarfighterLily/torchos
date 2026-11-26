/*
 * mkhearth: make a Hearth file system in a file (docs/storage.md, "Tools").
 *
 *	mkhearth [-s size] [-n name] [-u uuid] [-t time] [-r tar|dir] image
 *
 * -s makes the image that size (K, M or G), else it's the image's own.
 * -u gives the UUID as 32 hex digits (dashes allowed), else it's random.
 * -t is the time to stamp, in seconds since 1970 (default now; the
 * build gives 0, so the image is the same bytes each time).
 * -r fills it from a ustar archive (root.tar, whose modes and owners
 * it keeps) or a directory (modes from the host's).
 */
#include "hearthsys.h"
#include "hearth.h"
#include <time.h>
#include <sys/stat.h>
#include <dirent.h>

static Hfs *fs;
static char *argv0;

static noreturn void
usage(void)
{
	fprintf(stderr, "usage: %s [-s size] [-n name] [-u uuid] [-t time] [-r tar|dir] image\n", argv0);
	exit(2);
}

static noreturn void
fail(char *what, char *why)
{
	fprintf(stderr, "%s: %s: %s\n", argv0, what, why);
	exit(1);
}

static u64
size(char *s)
{
	char *e;
	u64 n;

	n = strtoull(s, &e, 0);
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

/* A random UUID, version 4: from the clock, as the host gives no better portably. */
static void
randuuid(uchar *u)
{
	u64 x;
	int i;

	x = (u64)time(nil) * 6364136223846793005ULL ^ (u64)clock() ^ (u64)(uintptr_t)u;
	for(i = 0; i < 16; i++){
		x ^= x << 13;
		x ^= x >> 7;
		x ^= x << 17;
		u[i] = x >> 24;
	}
	u[6] = (u[6] & 0x0F) | 0x40;
	u[8] = (u[8] & 0x3F) | 0x80;
}

/* The directory path names, made as needed: its inode, held. */
static Hinode*
walkdir(char *path, int make, u32 uid)
{
	Hinode *dp, *ip;
	char *s, *e, c;
	u64 ino;

	dp = higet(fs, Iroot);
	for(s = path; *s != 0; s = e){
		while(*s == '/')
			s++;
		if(*s == 0)
			break;
		for(e = s; *e != 0 && *e != '/'; e++)
			;
		c = *e;
		*e = 0;
		ino = hlookup(fs, dp, s, e - s);
		if(ino != 0)
			ip = higet(fs, ino);
		else if(make)
			ip = hcreate(fs, dp, s, DMDIR|0755, uid);
		else
			fail(path, Enonexist);
		*e = c;
		hiput(fs, dp);
		dp = ip;
		if((dp->d.mode & DMDIR) == 0)
			fail(path, Enotdir);
	}
	return dp;
}

/* path made as a file or directory with the given contents and mode */
static void
add(char *path, int isdir, u32 mode, u64 mtime, char *owner, uchar *data, u64 len)
{
	Hinode *dp, *ip;
	char *slash, *name;
	u32 uid;
	u64 ino, t;

	while(path[0] == '.' && path[1] == '/')
		path += 2;
	while(*path == '/')
		path++;
	len = isdir ? 0 : len;
	if(path[0] == 0 || strcmp(path, ".") == 0)
		return;
	if(waserror())
		fail(path, herrstr());
	uid = hnameid(fs, owner != nil && owner[0] != 0 ? owner : "torch");
	slash = strrchr(path, '/');
	if(slash != nil && slash[1] == 0){	/* a directory, as tar writes them */
		*slash = 0;
		slash = strrchr(path, '/');
	}
	if(slash != nil){
		*slash = 0;
		dp = walkdir(path, 1, uid);
		*slash = '/';
		name = slash+1;
	}else{
		dp = higet(fs, Iroot);
		name = path;
	}
	ino = hlookup(fs, dp, name, strlen(name));
	if(ino != 0){
		ip = higet(fs, ino);
		if(((ip->d.mode & DMDIR) != 0) != isdir)
			fail(path, "a file and a directory");
	}else
		ip = hcreate(fs, dp, name, (isdir ? DMDIR : 0) | (mode & 0777), uid);
	if(!isdir){
		htrunc(fs, ip, 0);
		if(len > 0)
			hwrite(fs, ip, data, len, 0);
	}
	ip->d.mode = (ip->d.mode & DMDIR) | (mode & 0777);
	t = mtime * 1000000000ULL;
	ip->d.atime = ip->d.mtime = ip->d.ctime = ip->d.btime = t;
	hiupdate(fs, ip);
	hiput(fs, ip);
	hiput(fs, dp);
	poperror();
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

static void
fromtar(char *file)
{
	FILE *f;
	uchar h[512], *data;
	char path[260], owner[33];
	u64 len, pad;
	int type;

	f = fopen(file, "rb");
	if(f == nil)
		fail(file, "can't open");
	while(fread(h, 1, 512, f) == 512){
		if(h[0] == 0)
			break;
		if(memcmp(h+257, "ustar", 5) != 0)
			fail(file, "not a ustar archive");
		path[0] = 0;
		if(h[345] != 0){
			snprint(path, sizeof path, "%.155s/", (char*)h+345);
		}
		snprint(path + strlen(path), sizeof path - strlen(path), "%.100s", (char*)h);
		snprint(owner, sizeof owner, "%.32s", (char*)h+265);
		len = octal(h+124, 12);
		type = h[156];
		data = nil;
		if(type == '0' || type == 0){
			data = malloc(len ? len : 1);
			if(data == nil || fread(data, 1, len, f) != len)
				fail(file, "short archive");
			pad = (512 - len%512) % 512;
			fseeko(f, pad, SEEK_CUR);
			add(path, 0, octal(h+100, 8), octal(h+136, 12), owner, data, len);
			free(data);
		}else if(type == '5')
			add(path, 1, octal(h+100, 8), octal(h+136, 12), owner, nil, 0);
		else
			fail(path, "only files and directories go in a hearth image");
	}
	fclose(f);
}

static void
fromdir(char *top, char *rel)
{
	DIR *d;
	struct dirent *e;
	struct stat st;
	char host[1024], path[1024];
	uchar *data;
	FILE *f;

	snprint(host, sizeof host, "%s/%s", top, rel);
	d = opendir(host);
	if(d == nil)
		fail(host, "can't open");
	while((e = readdir(d)) != nil){
		if(strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
			continue;
		snprint(path, sizeof path, "%s%s%s", rel, rel[0] ? "/" : "", e->d_name);
		snprint(host, sizeof host, "%s/%s", top, path);
		if(stat(host, &st) < 0)
			fail(host, "can't stat");
		if(S_ISDIR(st.st_mode)){
			add(path, 1, 0755, st.st_mtime, nil, nil, 0);
			fromdir(top, path);
			continue;
		}
		data = malloc(st.st_size ? st.st_size : 1);
		f = fopen(host, "rb");
		if(data == nil || f == nil || fread(data, 1, st.st_size, f) != (usize)st.st_size)
			fail(host, "can't read");
		fclose(f);
		add(path, 0, st.st_mode & 0777, st.st_mtime, nil, data, st.st_size);
		free(data);
	}
	closedir(d);
}

int
main(int argc, char **argv)
{
	char *name, *root, *image;
	u64 sz;
	uchar uuid[16];
	int haveuuid, i;
	Bdev *dev;
	struct stat st;

	argv0 = "mkhearth";
	name = "torch";
	root = nil;
	sz = 0;
	haveuuid = 0;
	hosttime = (vlong)time(nil) * 1000000000LL;
	for(i = 1; i < argc && argv[i][0] == '-'; i++){
		if(i+1 >= argc)
			usage();
		switch(argv[i][1]){
		case 's': sz = size(argv[++i]); break;
		case 'n': name = argv[++i]; break;
		case 'u': parseuuid(argv[++i], uuid); haveuuid = 1; break;
		case 't': hosttime = strtoll(argv[++i], nil, 10) * 1000000000LL; break;
		case 'r': root = argv[++i]; break;
		default: usage();
		}
	}
	if(i != argc-1)
		usage();
	image = argv[i];
	if(!haveuuid)
		randuuid(uuid);
	dev = bdevfile(image, sz / Hbsize, sz != 0);
	if(dev == nil)
		fail(image, "can't open");
	if(waserror())
		fail(image, herrstr());
	hformat(dev, dev->nblock, name, uuid);
	fs = hmount(dev, 0);
	poperror();
	if(root != nil){
		if(stat(root, &st) < 0)
			fail(root, "can't stat");
		if(S_ISDIR(st.st_mode))
			fromdir(root, "");
		else
			fromtar(root);
	}
	if(waserror())
		fail(image, herrstr());
	hunmount(fs);
	poperror();
	bdevclose(dev);
	return 0;
}
