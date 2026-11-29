#include <u.h>
#include <libc.h>
#include <fat.h>

/*
 * mkfat: make a FAT file system in a file or partition (docs/storage.md,
 * "FAT"; mkfat(8)): libfat's fatformat.
 *
 *	mkfat [-v] [-t 12|16|32] [-c sectors] [-n label] [-s size] file
 */

static int devfd;

static noreturn void
usage(void)
{
	fprint(2, "usage: mkfat [-v] [-t 12|16|32] [-c sectors] [-n label] [-s size] file\n");
	exits("usage");
}

static int
devio(Fat *f, int write, void *buf, long n, vlong off)
{
	uchar *p;
	long k;

	USED(f);
	for(p = buf; n > 0; p += k, off += k, n -= k){
		k = write ? pwrite(devfd, p, n, off) : pread(devfd, p, n, off);
		if(k < 0)
			return -1;
		if(k == 0){
			werrstr("i/o error: past the device's end");
			return -1;
		}
	}
	return 0;
}

static int
devflush(Fat *f)
{
	USED(f);
	return fsync(devfd);
}

static u32
now(void)
{
	return time(nil);
}

static vlong
size(char *s)
{
	char *e;
	vlong n, mul;

	n = 0;
	for(e = s; *e >= '0' && *e <= '9'; e++)
		if((n = n*10 + (*e - '0')) > 1LL<<50)
			usage();
	if(e == s)
		usage();
	mul = 1;
	switch(*e){
	case 'k': case 'K': mul = 1024; e++; break;
	case 'm': case 'M': mul = 1024*1024; e++; break;
	case 'g': case 'G': mul = 1024*1024*1024; e++; break;
	}
	if(*e != 0 || n == 0 || n > (1LL<<50)/mul)
		usage();
	return n*mul;
}

void
main(int argc, char **argv)
{
	Fat f;
	Ffmt m;
	Dir d;
	char *file, *label;
	vlong sz;
	uint i;
	int verbose;

	memset(&f, 0, sizeof f);
	memset(&m, 0, sizeof m);
	sz = 0;
	verbose = 0;
	ARGBEGIN{
	case 't':
		m.type = atoi(EARGF(usage()));
		if(m.type == 0)
			usage();
		break;
	case 'c':
		m.clussec = atoi(EARGF(usage()));
		if(m.clussec == 0)
			usage();
		break;
	case 'n':
		label = EARGF(usage());
		if(strlen(label) >= sizeof m.label)
			sysfatal("the label is longer than 11 characters");
		for(i = 0; label[i] != 0; i++)
			m.label[i] = label[i] >= 'a' && label[i] <= 'z' ? label[i] - 'a' + 'A' : label[i];
		break;
	case 's':
		sz = size(EARGF(usage()));
		break;
	case 'v':
		verbose = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc != 1)
		usage();
	file = argv[0];

	/* -s: a file made that size, or a partition used that far */
	devfd = -1;
	if(sz != 0)
		devfd = create(file, ORDWR, 0666);
	if(devfd < 0)
		devfd = open(file, ORDWR);
	if(devfd < 0 || dirfstat(devfd, &d) < 0)
		sysfatal("%s: %r", file);
	if(sz == 0 || (d.length > 0 && d.length < sz))
		sz = d.length;
	else if(d.length == 0 && pwrite(devfd, "", 1, sz-1) != 1)	/* its last byte, so it's that long */
		sysfatal("%s: %r", file);
	m.serial = nsec() / 1000;
	f.io = devio;
	f.flush = devflush;
	f.now = now;
	if(fatformat(&f, sz, &m) < 0 || fsync(devfd) < 0)
		sysfatal("%s: %r", file);
	if(verbose)
		print("FAT%d, %u free clusters of %u sectors\n", m.type, m.nfree, m.clussec);
	exits(nil);
}
