#include <u.h>
#include <libc.h>
#include <usb.h>

/*
 * usb/probe: what's plugged in, as the devices say (usb(4)): a line for each,
 * and with -v its configurations, interfaces and endpoints.
 *
 *	usb/probe [-v] [device...]
 */

static int verbose;

static char*
classname(int c)
{
	switch(c){
	case Cdevice:
		return "by interface";
	case Caudio:
		return "audio";
	case Ccomm:
		return "communications";
	case Chid:
		return "hid";
	case Cstorage:
		return "storage";
	case Chub:
		return "hub";
	case Cdata:
		return "data";
	case Cvendor:
		return "its maker's";
	}
	return "other";
}

static void
configs(Usb *d)
{
	static char *types[] = {"control", "iso", "bulk", "interrupt"};
	const uchar *p;
	Uifdesc f;
	Uepdesc e;
	int i, j, n;

	for(p = d->confs; p - d->confs < d->nconfs; p += n){
		if((n = usbfindconf(p, d->nconfs - (p - d->confs), -1, &p)) < 0)
			break;
		print("\tconfig %d%s\n", p[5], p[5] == d->value ? " *" : "");
		for(i = 0; usbiface(p, n, i, &f) == 0; i++){
			print("\t\tinterface %d.%d %d.%d.%d %s\n", f.no, f.alt, f.class, f.sub, f.proto, classname(f.class));
			for(j = 0; usbendpt(&f, j, &e) == 0; j++)
				print("\t\t\tep%d%s %s %d\n", e.addr, e.in ? "in" : "out", types[e.type], e.mps);
		}
	}
}

static int
probe(char *no)
{
	char m[128], p[128], s[128];
	Usb *d;

	if((d = usbopen(no)) == nil){
		fprint(2, "usb/probe: %s: %r\n", no);
		return -1;
	}
	usbstring(d, d->mfr, m, sizeof m);
	usbstring(d, d->product, p, sizeof p);
	usbstring(d, d->serial, s, sizeof s);
	print("%s %04x/%04x %d.%d.%d '%s' '%s' '%s'\n", d->no, d->vid, d->did, d->class, d->sub, d->proto, m, p, s);
	if(verbose)
		configs(d);
	usbclose(d);
	return 0;
}

static int
byno(const void *a, const void *b)
{
	return atoi(((Dir*)a)->name) - atoi(((Dir*)b)->name);
}

void
main(int argc, char *argv[])
{
	Dir *dir;
	long i, n;
	int fd, bad;

	ARGBEGIN{
	case 'v':
		verbose = 1;
		break;
	default:
		fprint(2, "usage: usb/probe [-v] [device...]\n");
		exits("usage");
	}ARGEND
	bad = 0;
	for(i = 0; i < argc; i++)
		bad |= probe(argv[i]) < 0;
	if(argc == 0){
		if((fd = open("/dev/usb", OREAD)) < 0)
			sysfatal("/dev/usb: %r");
		n = dirread(fd, &dir);
		close(fd);
		if(n > 0)
			qsort(dir, n, sizeof dir[0], byno);
		for(i = 0; i < n; i++)
			if(dir[i].qid.type & QTDIR)
				bad |= probe(dir[i].name) < 0;
	}
	exits(bad ? "errors" : nil);
}
