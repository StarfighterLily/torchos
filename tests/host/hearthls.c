/*
 * hearthls: what's in a Hearth file system, for tools/crashtest.py:
 * mounted (its journal replayed), every directory and file listed as
 * cmd/crashfs.c lists them, "dir PATH" and "file PATH LENGTH HASH"
 * (FNV-1a of the bytes), and unmounted.
 *
 *	hearthls offset size image
 *
 * Its place is size bytes from byte offset of the image.
 */
#include "hearthsys.h"
#include "hearth.h"

static uchar buf[128*1024];

static void
list(Hfs *fs, u64 ino, char *path)
{
	Hinode *dp, *ip;
	Hdirent e;
	char name[1024];
	u64 off, at;
	u32 h;
	long n, i;

	dp = higet(fs, ino);
	for(off = 0; hdirnext(fs, dp, &off, &e); ){
		snprint(name, sizeof name, "%s%s%s", path, path[0] ? "/" : "", e.name);
		ip = higet(fs, e.ino);
		if(ip->d.mode & DMDIR){
			print("dir %s\n", name);
			hiput(fs, ip);
			list(fs, e.ino, name);
			continue;
		}
		h = 2166136261U;
		for(at = 0; (n = hread(fs, ip, buf, sizeof buf, at)) > 0; at += n)
			for(i = 0; i < n; i++)
				h = (h ^ buf[i]) * 16777619U;
		print("file %s %llu %08x\n", name, at, h);
		hiput(fs, ip);
	}
	hiput(fs, dp);
}

int
main(int argc, char **argv)
{
	Bdev *dev;
	Hfs *fs;

	if(argc != 4){
		fprintf(stderr, "usage: hearthls offset size image\n");
		return 2;
	}
	dev = bdevfile(argv[3], strtoull(argv[1], nil, 10), strtoull(argv[2], nil, 10) / Bsize, 0);
	if(dev == nil){
		fprintf(stderr, "hearthls: %s: can't open\n", argv[3]);
		return 2;
	}
	hosttime = 1;
	if(waserror()){
		print("hearthls: %s\n", herrstr());
		return 1;
	}
	fs = hmount(dev, 0);
	list(fs, Iroot, "");
	hunmount(fs);
	poperror();
	bdevclose(dev);
	return 0;
}
