#include <u.h>
#include <libc.h>

/*
 * init: process 1 (docs/userland.md, "Startup"). It runs /lib/startup
 * with rc, then rc -i on the console, in a note group of its own (so
 * ^C reaches the shell and what it runs, not init). A shell that dies
 * of a note (killed, a fault) is replaced; one that ends of itself
 * (exit, Ctrl+D) ends init, and so the machine. init ignores notes.
 *
 * First the root (docs/storage.md, "Choosing the root at boot"), as
 * root= on the kernel's command line says: rom (or none) is the boot
 * image alone; hearth:UUID the Hearth file system with that UUID on any
 * disk, found by reading each partition's superblock; hearth:sdV0/hearth
 * that partition; ask lists what was found and asks on the console, as a
 * root that can't be had does too. A Hearth root's disk is made
 * writable, the file system attached as main, and bound at / with the
 * boot image after it, at / and /bin. Then the namespace is made from
 * /lib/namespace, the root's, in a clean namespace, and $rootdisk set to
 * the disk the root is on (sdC0), for /lib/startup; the live system has
 * none. The words nonet and notime on the command line set $nonet and $notime, for
 * the same. $objtype is the machine's kind, as Plan 9's was (x86_64 or
 * arm64, as the build names them), which cpp(1) looks for. $home is /home:
 * one owner, so one home, which cd goes to and rc's start-up file is in.
 *
 * A root that isn't on the machine's own disks may be on a USB one: then
 * (and to ask, since the keyboard may be USB too) usb/start is run early,
 * with /lib/usbdb.root's drivers, until there's a root. /lib/startup's
 * leaves what it has found alone.
 *
 * Where there is a file /adm/lantern, and the command line hasn't the word
 * nolantern, what runs is Lantern, whose first window runs the shell; rc
 * on the console if Lantern fails (there's no screen, say).
 */

enum {
	Nfound	= 32,
	Bsize	= 4096,		/* Hearth's superblock is block 1 */
	Ncmd	= 1024,
	Usbms	= 8000,		/* how long a USB disk is waited for */
	Askms	= 2000,		/* and before asking */
	Scanms	= 100,
};

typedef struct Found Found;
struct Found {
	char	path[64];	/* under #S: sdV0/hearth */
	uchar	uuid[16];
	char	name[32];
};

static Found found[Nfound];
static int nfound;
static uchar blk[Bsize];
static int usbpid;		/* the early usb/start */
#ifdef __aarch64__
#define OBJTYPE	"arm64"
#else
#define OBJTYPE	"x86_64"
#endif

static char rootdisk[64];	/* the disk the root is on, once it is */

/* the value of name= on the kernel's command line, in buf; 0 if there's none */
static int
bootarg(char *name, char *buf, int n)
{
	char cmd[Ncmd], *f[64];
	int fd, k, i, nf, len;

	if((fd = open("#c/bootargs", OREAD)) < 0)
		return 0;
	k = read(fd, cmd, sizeof cmd - 1);
	close(fd);
	if(k <= 0)
		return 0;
	cmd[k] = 0;
	if(k == sizeof cmd - 1)
		fprint(2, "init: the command line is longer than %d bytes: the rest isn't read\n", k);
	nf = getfields(cmd, f, nelem(f), 1, " \t\n");
	len = strlen(name);
	for(i = 0; i < nf; i++)
		if(strncmp(f[i], name, len) == 0 && f[i][len] == '='){
			snprint(buf, n, "%s", f[i] + len + 1);
			return 1;
		}
	return 0;
}

/* is the word alone on it? */
static int
bootword(char *word)
{
	char cmd[Ncmd], *f[64];
	int fd, k, i, nf;

	if((fd = open("#c/bootargs", OREAD)) < 0)
		return 0;
	k = read(fd, cmd, sizeof cmd - 1);
	close(fd);
	if(k <= 0)
		return 0;
	cmd[k] = 0;
	nf = getfields(cmd, f, nelem(f), 1, " \t\n");
	for(i = 0; i < nf; i++)
		if(strcmp(f[i], word) == 0)
			return 1;
	return 0;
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

/* 32 hex digits, dashes anywhere between them: 0, or -1 if it isn't one */
static int
parseuuid(char *s, uchar *u)
{
	int n, h, l;

	for(n = 0; n < 16; n++){
		while(*s == '-')
			s++;
		if((h = hexval(s[0])) < 0 || (l = hexval(s[1])) < 0)
			return -1;
		u[n] = h<<4 | l;
		s += 2;
	}
	return *s == 0 ? 0 : -1;
}

static void
fmtuuid(uchar *u, char *buf, int n)
{
	snprint(buf, n, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
		u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
}

/* is #S/path a Hearth file system? Its UUID and name in f */
static int
probe(char *path, Found *f)
{
	char buf[80];
	int fd, ok;

	if(strlen(path) >= sizeof f->path)
		return 0;	/* longer than any name #S gives */
	snprint(buf, sizeof buf, "#S/%s", path);
	if((fd = open(buf, OREAD)) < 0)
		return 0;
	ok = pread(fd, blk, Bsize, Bsize) == Bsize && memcmp(blk, "HEARTH1\0", 8) == 0;
	close(fd);
	if(!ok)
		return 0;
	snprint(f->path, sizeof f->path, "%s", path);
	memmove(f->uuid, blk + 24, 16);
	memmove(f->name, blk + 40, 31);
	f->name[31] = 0;
	return 1;
}

/* every Hearth file system on every disk: a partition, or a whole disk (its data) */
static void
scan(void)
{
	Dir *disks, *files;
	char buf[80];
	long nd, nf, i, j;
	int fd;

	nfound = 0;
	if((fd = open("#S", OREAD)) < 0)
		return;
	nd = dirread(fd, &disks);
	close(fd);
	for(i = 0; i < nd; i++){
		if(!(disks[i].qid.type & QTDIR))
			continue;
		snprint(buf, sizeof buf, "#S/%s", disks[i].name);
		if((fd = open(buf, OREAD)) < 0)
			continue;
		nf = dirread(fd, &files);
		close(fd);
		for(j = 0; j < nf && nfound < Nfound; j++){
			if(strcmp(files[j].name, "ctl") == 0)
				continue;
			snprint(buf, sizeof buf, "%s/%s", disks[i].name, files[j].name);
			if(probe(buf, &found[nfound]))
				nfound++;
		}
		if(nf > 0)
			free(files);
	}
	if(nd > 0)
		free(disks);
}

/* a file system root= can name: a path under #S, or a UUID among those found; nil if none */
static Found*
lookup(char *spec)
{
	static Found one;
	uchar u[16];
	int i;

	if(strchr(spec, '/') != nil)
		return probe(spec, &one) ? &one : nil;
	if(parseuuid(spec, u) < 0)
		return nil;
	for(i = 0; i < nfound; i++)
		if(memcmp(found[i].uuid, u, 16) == 0)
			return &found[i];
	return nil;
}

/* "data" from a write to a control file: 0, or -1 with the error set */
static int
ctl(char *file, char *msg)
{
	int fd, r;

	if((fd = open(file, OWRITE)) < 0)
		return -1;
	r = write(fd, msg, strlen(msg)) == (long)strlen(msg) ? 0 : -1;
	close(fd);
	return r;
}

/* the Hearth file system at #S/path attached and bound at /, the boot image after it: 0, or -1 */
static int
mountroot(char *path)
{
	char disk[64], buf[128], cmd[128], *p;

	snprint(disk, sizeof disk, "%s", path);
	if((p = strchr(disk, '/')) != nil)
		*p = 0;
	snprint(buf, sizeof buf, "#S/%s/ctl", disk);
	if(ctl(buf, "writable") < 0){
		fprint(2, "init: %s: %r\n", buf);
		return -1;
	}
	snprint(cmd, sizeof cmd, "attach main #S/%s", path);
	if(ctl("#H/ctl", cmd) < 0){
		fprint(2, "init: %s: %r\n", cmd);
		ctl(buf, "readonly");	/* only the root's disk is to be writable */
		return -1;
	}
	if(rfork(RFCNAMEG) < 0 || bind("#H/main", "/", MREPL|MCREATE) < 0){
		fprint(2, "init: bind #H/main /: %r\n");
		ctl("#H/ctl", "detach main");	/* so another root can be main */
		ctl(buf, "readonly");
		return -1;
	}
	/* the disk's /bin made a union taking creates first, so a new program goes to the disk */
	if(bind("#R", "/", MAFTER) < 0 || bind("/bin", "/bin", MREPL|MCREATE) < 0 || bind("#R/bin", "/bin", MAFTER) < 0)
		fprint(2, "init: bind #R: %r\n");	/* the disk's own may be enough */
	chdir("/");
	snprint(rootdisk, sizeof rootdisk, "%s", disk);
	return 0;
}

/* a line from the console, its newline gone: 0 at its end */
static int
readline(char *buf, int n)
{
	int k;
	char c;

	k = 0;
	while(read(0, &c, 1) == 1){
		if(c == '\n'){
			buf[k] = 0;
			return 1;
		}
		if(k < n-1)
			buf[k++] = c;
	}
	buf[k] = 0;
	return k > 0;
}

/* the Hearth file systems found, and the owner asked which: nil for the boot image */
static Found*
ask(void)
{
	char line[128], u[40];
	Found *f;
	int i;

	for(;;){
		scan();
		print("init: Hearth file systems:%s\n", nfound == 0 ? " none" : "");
		for(i = 0; i < nfound; i++){
			fmtuuid(found[i].uuid, u, sizeof u);
			print("\t%s\t%s\t%s\n", found[i].path, found[i].name, u);
		}
		print("root (a path, a UUID, or rom): ");
		if(!readline(line, sizeof line) || strcmp(line, "rom") == 0 || line[0] == 0)
			return nil;
		if((f = lookup(line)) != nil)
			return f;
		print("init: %s: not a Hearth file system\n", line);
	}
}

/* drivers for USB disks and keyboards, in a namespace of the boot image's, if there's USB */
static void
usbstart(void)
{
	char *argv[] = {"/bin/usb/start", "-f", "/lib/usbdb.root", nil};
	Dir d;

	if(dirstat("#u/usb", &d) < 0)
		return;
	if((usbpid = rfork(RFPROC|RFFDG|RFNOTEG)) == 0){
		newns(nil, "/lib/namespace");
		exec(argv[0], argv);
		fprint(2, "init: %s: %r\n", argv[0]);
		exits("exec failed");
	}
}

/* no more of them, but what has been found keeps its driver */
static void
usbstop(void)
{
	char buf[32];

	if(usbpid <= 0)
		return;
	snprint(buf, sizeof buf, "#p/%d/ctl", usbpid);
	ctl(buf, "kill");
	sleep(Askms/10);		/* one that was just seen is being given its driver */
}

/* the root spec names, if there is one */
static Found*
named(char *spec)
{
	scan();
	return strncmp(spec, "hearth:", 7) == 0 ? lookup(spec + 7) : nil;
}

/* the root: 1 on Hearth, 0 the boot image, whose namespace is to be cleaned yet */
static int
findroot1(void)
{
	char spec[128];
	int ms, max;
	Found *f;

	if(!bootarg("root", spec, sizeof spec) || strcmp(spec, "rom") == 0)
		return 0;
	if((f = named(spec)) == nil){
		usbstart();
		max = strncmp(spec, "hearth:", 7) == 0 ? Usbms : Askms;
		for(ms = 0; usbpid > 0 && ms < max && f == nil; ms += Scanms){
			sleep(Scanms);
			f = named(spec);
		}
	}
	if(f == nil && strncmp(spec, "hearth:", 7) == 0)
		print("init: root=%s: not found\n", spec);
	else if(f == nil && strcmp(spec, "ask") != 0)
		print("init: root=%s: not a root\n", spec);
	for(;;){
		if(f == nil && (f = ask()) == nil)
			return 0;
		if(mountroot(f->path) == 0)
			return 1;
		f = nil;
	}
}

static int
findroot(void)
{
	int r;

	r = findroot1();
	usbstop();
	return r;
}

static void
ignore(void *u, char *msg)
{
	USED(u);
	USED(msg);
	noted(NCONT);
}

/* run argv in a child and wait for it; its end in buf */
static void
run(char **argv, int noteg, char *buf, int n)
{
	Waitmsg *w;
	int pid;

	switch(pid = rfork(RFPROC|RFFDG|RFENVG|(noteg ? RFNOTEG : 0))){
	case -1:
		fprint(2, "init: fork: %r\n");
		snprint(buf, n, "fork failed");
		return;
	case 0:
		notify(nil);
		if(noteg){
			/* the console's ^C goes to the group that opened it to read last: this one */
			close(0);
			if(open("/dev/cons", OREAD) != 0)
				exits("no console");
		}
		exec(argv[0], argv);
		fprint(2, "init: %s: %r\n", argv[0]);
		exits("exec failed");
	}
	for(;;){
		if((w = wait()) == nil){
			/* a note (ignored, but it ends the wait) isn't the shell's end */
			snprint(buf, n, "%r");
			if(strcmp(buf, "interrupted") == 0)
				continue;
			snprint(buf, n, "no child");
			return;
		}
		if(w->pid == pid)
			break;
		free(w);
	}
	snprint(buf, n, "%s", w->msg);
	free(w);
}

/* did the shell die of a note, rather than end of itself? */
static int
killed(char *msg)
{
	return strcmp(msg, "kill") == 0 || strncmp(msg, "sys: ", 5) == 0;
}

void
main(int argc, char *argv[])
{
	char *startup[] = {"/bin/rc", "/lib/startup", nil};
	char *shell[] = {"/bin/rc", "-i", nil};
	char *lantern[] = {"/bin/lantern", nil};
	char msg[ERRMAX];
	int windows;
	Dir d;

	USED(argc);
	USED(argv);
	notify(ignore);
	/* a line that fails has said why itself; the rest still made the namespace */
	if(findroot())
		addns(nil, "/lib/namespace");	/* the clean namespace mountroot made */
	else
		newns(nil, "/lib/namespace");
	putenv("objtype", OBJTYPE);
	if(rootdisk[0] != 0)
		putenv("rootdisk", rootdisk);
	if(dirstat("/home", &d) == 0 && (d.mode & DMDIR))
		putenv("home", "/home");
	if(bootword("nonet"))
		putenv("nonet", "1");
	if(bootword("notime"))
		putenv("notime", "1");
	if(dirstat("/lib/startup", &d) == 0)
		run(startup, 0, msg, sizeof msg);
	windows = dirstat("/adm/lantern", &d) == 0 && !bootword("nolantern");
	for(;;){
		run(windows ? lantern : shell, 1, msg, sizeof msg);
		if(windows && msg[0] != 0){
			fprint(2, "init: lantern: %s\n", msg);
			windows = 0;
			continue;
		}
		if(!killed(msg))
			break;
		fprint(2, "init: rc died: %s; starting another\n", msg);
	}
	exits(nil);
}
