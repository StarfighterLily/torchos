#include <u.h>
#include <libc.h>
#include <usb.h>

/*
 * usb/start: a driver for each USB device as it's plugged in (docs/
 * platforms.md, "USB"; usb(4)). Run by /lib/startup; it goes on in the
 * background.
 *
 *	usb/start [-f] [drivers]
 *
 * drivers is /lib/usbdb if not given: lines of what a device or one of its
 * interfaces is, and the program that drives it, the first that fits:
 *
 *	3.1.1		usb/kb		class, subclass, protocol; * is any
 *	0525/a4a2	usb/ether	a vendor and device
 *
 * A device is put in its first configuration that has an interface with a
 * driver, and each such interface's driver run, as "usb/kb 3 0": the
 * device's number, and the interface's. A process waits for them, one for
 * each device; a driver that fails while its device is there is said so, and left.
 * -f stays in the foreground.
 *
 * A device that's in a configuration already is somebody's, and left to
 * them: init's, which has an early usb/start find the root's disk.
 */

enum {
	Ndriver	= 64,
	Nifs	= 32,
	Maxarg	= 8,
};

typedef struct Driver Driver;
struct Driver {
	int	vid, did;	/* -1: by class */
	int	class, sub, proto;	/* -1: any */
	char	*argv[Maxarg];
	int	argc;
};

static Driver drivers[Ndriver];
static int ndriver;

static void
usage(void)
{
	fprint(2, "usage: usb/start [-f] [drivers]\n");
	exits("usage");
}

/* a number in s up to the character end, or * for -1; what follows, or nil if it isn't one */
static char*
number(char *s, int base, int end, int *v)
{
	char *e;

	if(s[0] == '*' && s[1] == end){
		*v = -1;
		return s + (end != 0 ? 2 : 1);
	}
	*v = strtol(s, &e, base);
	if(e == s || *e != end)
		return nil;
	return e + (end != 0);
}

static int
parse(char *line, Driver *d)
{
	char *f[Maxarg+1], *p;
	int nf, i;

	if((p = strchr(line, '#')) != nil)
		*p = 0;
	nf = tokenize(line, f, nelem(f));
	if(nf == 0)
		return 0;
	if(nf < 2)
		return -1;
	d->vid = d->did = -1;
	if(strchr(f[0], '/') != nil){
		if((p = number(f[0], 16, '/', &d->vid)) == nil || number(p, 16, 0, &d->did) == nil)
			return -1;
	}else if((p = number(f[0], 10, '.', &d->class)) == nil || (p = number(p, 10, '.', &d->sub)) == nil ||
	   number(p, 10, 0, &d->proto) == nil)
		return -1;
	d->argc = nf - 1;
	for(i = 0; i < d->argc; i++)
		if((d->argv[i] = strdup(f[i+1])) == nil)
			sysfatal("no memory");
	return 1;
}

static void
readdrivers(char *file)
{
	char buf[8192], *p, *e;
	int fd, n, line, r;

	if((fd = open(file, OREAD)) < 0)
		sysfatal("%s: %r", file);
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if(n < 0)
		sysfatal("%s: %r", file);
	buf[n] = 0;
	line = 1;
	for(p = buf; *p != 0; p = e, line++){
		if((e = strchr(p, '\n')) != nil)
			*e++ = 0;
		else
			e = p + strlen(p);
		if(ndriver == Ndriver)
			sysfatal("%s: more than %d drivers", file, Ndriver);
		if((r = parse(p, &drivers[ndriver])) < 0)
			fprint(2, "usb/start: %s:%d: not a driver\n", file, line);
		ndriver += r > 0;
	}
}

static Driver*
find(Usb *d, Uifdesc *f)
{
	Driver *v;

	for(v = drivers; v < drivers + ndriver; v++)
		if(v->vid >= 0 || v->did >= 0){
			if((v->vid < 0 || v->vid == d->vid) && (v->did < 0 || v->did == d->did))
				return v;
		}else if((v->class < 0 || v->class == f->class) && (v->sub < 0 || v->sub == f->sub) && (v->proto < 0 || v->proto == f->proto))
			return v;
	return nil;
}

/* the drivers for d's interfaces in the configuration it's looking at, the first setting of each; how many */
static int
match(Usb *d, Driver **v, int *ifno)
{
	Uifdesc f;
	int i, j, n;

	n = 0;
	for(i = 0; usbiface(d->conf, d->nconf, i, &f) == 0 && n < Nifs; i++){
		for(j = 0; j < n && ifno[j] != f.no; j++)
			;
		if(j < n || (v[n] = find(d, &f)) == nil)
			continue;
		ifno[n++] = f.no;
	}
	return n;
}

static int
run(Usb *d, Driver *v, int ifno)
{
	char *argv[Maxarg+3], path[128], num[16];
	int i, pid;

	switch(pid = rfork(RFPROC|RFFDG|RFNOTEG)){
	case -1:
		fprint(2, "usb/start: %r\n");
		return -1;
	case 0:
		for(i = 0; i < v->argc; i++)
			argv[i] = v->argv[i];
		snprint(num, sizeof num, "%d", ifno);
		argv[i++] = d->no;
		argv[i++] = num;
		argv[i] = nil;
		snprint(path, sizeof path, "%s%s", v->argv[0][0] == '/' ? "" : "/bin/", v->argv[0]);
		close(d->ep0);
		exec(path, argv);
		sysfatal("%s: %r", path);
	}
	return pid;
}

static void
device(char *no)
{
	Driver *v[Nifs];
	Waitmsg *w;
	int ifno[Nifs], pid[Nifs], i, n, fd;
	const uchar *p;
	Usb *d;
	Dir dir;

	if((d = usbopen(no)) == nil)
		exits(nil);		/* it has gone again */
	if(d->value != 0)
		exits(nil);
	n = 0;
	for(p = d->confs; p - d->confs + Dconflen <= d->nconfs; p = d->conf + d->nconf){
		if(usbpick(d, p[5]) < 0 || d->conf < p)
			exits(nil);
		if((n = match(d, v, ifno)) > 0)
			break;
	}
	if(n == 0)
		exits(nil);
	if(usbctl(d, "config %d", d->conf[5]) < 0){
		if(dirstat(d->dir, &dir) == 0)
			fprint(2, "usb/start: usb %s: %r\n", no);
		exits("config");
	}
	for(i = 0; i < n; i++)
		pid[i] = run(d, v[i], ifno[i]);
	close(d->ep0);
	for(;;){
		if((w = wait()) == nil){
			char err[ERRMAX];

			snprint(err, sizeof err, "%r");
			if(strcmp(err, "interrupted") == 0)
				continue;
			break;
		}
		for(i = 0; i < n && pid[i] != w->pid; i++)
			;
		/* one whose device has gone ended because of that */
		if(i < n && w->msg[0] != 0 && (fd = open(d->dir, OREAD)) >= 0){
			close(fd);
			fprint(2, "usb/start: %s %s %d: %s\n", v[i]->argv[0], no, ifno[i], w->msg);
		}
		free(w);
	}
	exits(nil);
}

void
main(int argc, char *argv[])
{
	char no[16], *p;
	int fd, n, fg;

	fg = 0;
	ARGBEGIN{
	case 'f':
		fg = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc > 1)
		usage();
	readdrivers(argc == 1 ? argv[0] : "/lib/usbdb");
	if((fd = open("/dev/usb/new", OREAD)) < 0)
		sysfatal("/dev/usb/new: %r");
	if(!fg)
		switch(rfork(RFPROC|RFFDG|RFNOTEG|RFNOWAIT)){
		case -1:
			sysfatal("%r");
		case 0:
			break;
		default:
			exits(nil);
		}
	while((n = read(fd, no, sizeof no - 1)) > 0){
		no[n] = 0;
		if((p = strchr(no, '\n')) != nil)
			*p = 0;
		switch(rfork(RFPROC|RFFDG|RFNOTEG|RFNOWAIT)){
		case -1:
			fprint(2, "usb/start: usb %s: %r\n", no);
			break;
		case 0:
			close(fd);
			device(no);
		}
	}
	sysfatal("/dev/usb/new: %r");
}
