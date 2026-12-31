#include <u.h>
#include <libc.h>
#include <disk.h>

/*
 * disk/sd: what the disks are, and how they do (disk/sd(8)).
 *
 *	disk/sd				a line for each disk
 *	disk/sd [-a] disk...		more of these; -a: every attribute too
 *
 * A disk is one of #S's by its name, or its directory, which may be another
 * machine's. What's read is ctl, and where there are any identify and
 * smart (sd(3)): what the disk itself answers to IDENTIFY DEVICE and to
 * SMART's READ DATA, READ THRESHOLDS and RETURN STATUS (AT Attachment 8 -
 * ATA/ATAPI Command Set, T13/1699-D, 7.16 and 7.53). The layout of an
 * attribute and what its number means are no standard's: they're what the
 * disks' makers do, and what smartmontools knows of it.
 */

enum {
	Idlen	= 512,
	Smartlen = 512+512+2,
	Nattr	= 30,
	Maxdisk	= 64,

	Nofile	= -2,

	/* a disk's verdict on itself */
	Unknown	= 0,
	Good,
	Failing,

	Prefail	= 1<<0,		/* an attribute's flags: past its limit is a disk about to fail, not only an old one */
};

typedef struct Attr Attr;
struct Attr {
	int	id;
	int	flags;
	int	value, worst;
	int	limit;		/* 0 if it has none */
	uvlong	raw;
};

typedef struct Sd Sd;
struct Sd {
	char	*name;
	char	model[64];
	uvlong	nsect;
	uint	secsize;
	int	hasid;
	u16	id[Idlen/2];
	int	health;
	char	why[ERRMAX];	/* why it's Unknown, if it might not have been */
	int	badsum;
	Attr	attr[Nattr];
	int	nattr;
};

static struct {
	int	id;
	char	*name;
} names[] = {
	{1, "read errors"},
	{3, "spin-up time"},
	{4, "starts and stops"},
	{5, "sectors replaced"},
	{7, "seek errors"},
	{9, "hours on"},
	{10, "spin-up retries"},
	{12, "times turned on"},
	{173, "wear"},
	{174, "power lost"},
	{177, "wear"},
	{183, "link slowed down"},
	{184, "end-to-end errors"},
	{187, "errors not mended"},
	{188, "commands timed out"},
	{189, "heads flew high"},
	{190, "temperature of the air"},
	{191, "knocks"},
	{192, "heads parked in a hurry"},
	{193, "heads parked"},
	{194, "temperature"},
	{195, "errors mended"},
	{196, "times a sector was replaced"},
	{197, "sectors waiting to be replaced"},
	{198, "sectors lost"},
	{199, "link errors"},
	{231, "life left"},
	{233, "wear of the flash"},
	{240, "hours the heads flew"},
	{241, "written"},
	{242, "read"},
};

static int aflag;
static int failing, trouble;

static noreturn void
usage(void)
{
	fprint(2, "usage: disk/sd [-a] [disk...]\n");
	exits("usage");
}

/* all of a file, n bytes of it at most; how much, or -1, or Nofile if it can't be opened */
static long
readfile(char *dir, char *file, void *buf, long n)
{
	char *path;
	long k, r;
	int fd;

	if((path = smprint("%s/%s", dir, file)) == nil)
		sysfatal("no memory");
	fd = open(path, OREAD);
	free(path);
	if(fd < 0)
		return Nofile;
	for(k = 0; k < n; k += r)
		if((r = read(fd, (char*)buf + k, n - k)) <= 0){
			if(r < 0)
				k = -1;
			break;
		}
	close(fd);
	return k;
}

static uvlong
number(char **s)
{
	uvlong n;

	while(**s == ' ')
		++*s;
	for(n = 0; **s >= '0' && **s <= '9'; ++*s)
		n = n*10 + **s - '0';
	return n;
}

/* model, sectors and their size, from ctl's comments; -1 if they aren't there */
static int
readctl(Sd *d, char *dir)
{
	char buf[2048], *p, *e;
	long n;

	if((n = readfile(dir, "ctl", buf, sizeof buf - 1)) < 0)
		return -1;
	buf[n] = 0;
	for(p = buf; p != nil && *p != 0; p = e){
		if((e = strchr(p, '\n')) != nil)
			*e++ = 0;
		if(strncmp(p, "# model ", 8) == 0)
			snprint(d->model, sizeof d->model, "%s", p+8);
		else if(strncmp(p, "# sectors ", 10) == 0){
			p += 10;
			d->nsect = number(&p);
			d->secsize = number(&p);
		}
	}
	if(d->secsize == 0){
		werrstr("not a disk");
		return -1;
	}
	return 0;
}

/* do n bytes add up to nothing? */
static int
sumok(uchar *p, int n)
{
	uchar s;

	for(s = 0; n > 0; n--)
		s += *p++;
	return s == 0;
}

static void
readsmart(Sd *d, uchar *b)
{
	uchar *p, *q;
	Attr *a;
	int i, j;

	if(b[1024] == 0x4f && b[1025] == 0xc2)
		d->health = Good;
	else if(b[1024] == 0xf4 && b[1025] == 0x2c)
		d->health = Failing;
	else
		snprint(d->why, sizeof d->why, "the disk's answer makes no sense");
	d->badsum = !sumok(b, 512) || !sumok(b+512, 512);
	for(i = 0; i < Nattr; i++){
		p = b + 2 + 12*i;
		if(p[0] == 0)
			continue;
		a = &d->attr[d->nattr++];
		a->id = p[0];
		a->flags = p[1] | p[2]<<8;
		a->value = p[3];
		a->worst = p[4];
		a->raw = 0;
		for(j = 5; j >= 0; j--)
			a->raw = a->raw<<8 | p[5+j];
		a->limit = 0;
		for(j = 0; j < Nattr; j++){
			q = b + 512 + 2 + 12*j;
			if(q[0] == a->id && q[1] <= 253)	/* 254 and 255 aren't limits */
				a->limit = q[1];
		}
	}
}

/* what's in dir's file, n bytes: 1; 0 if there's none; -1, and why, if the disk was asked and didn't say */
static int
answer(Sd *d, char *dir, char *file, uchar *b, long n)
{
	long k;

	if((k = readfile(dir, file, b, n)) == n)
		return 1;
	if(k == Nofile)
		return 0;
	if(k >= 0)
		werrstr("the disk said too little");
	snprint(d->why, sizeof d->why, "%r");
	if(strcmp(d->why, "SMART is off") != 0)
		trouble = 1;
	return -1;
}

static int
readdisk(Sd *d, char *name)
{
	uchar b[Smartlen];
	char *dir;
	int i, r;

	memset(d, 0, sizeof *d);
	d->name = name;
	dir = strchr(name, '/') != nil ? strdup(name) : smprint("/dev/%s", name);
	if(dir == nil)
		sysfatal("no memory");
	if(readctl(d, dir) < 0){
		fprint(2, "disk/sd: %s: %r\n", name);
		free(dir);
		trouble = 1;
		return -1;
	}
	if((r = answer(d, dir, "identify", b, Idlen)) > 0){
		d->hasid = 1;
		for(i = 0; i < Idlen/2; i++)
			d->id[i] = b[2*i] | b[2*i+1]<<8;
	}
	/* one that didn't answer that isn't asked again: it may have taken half a minute not to */
	if(r >= 0 && answer(d, dir, "smart", b, Smartlen) > 0)
		readsmart(d, b);
	free(dir);
	if(d->health == Failing)
		failing = 1;
	return 0;
}

static char*
health(Sd *d)
{
	static char *s[] = {[Unknown] = "-", [Good] = "good", [Failing] = "FAILING"};

	return s[d->health];
}

static void
brief(Sd *d)
{
	char s[32];

	print("%-6s %-8s %8s  %s%s%s\n", d->name, health(d), diskspace(s, sizeof s, d->nsect*d->secsize), d->model,
		d->why[0] != 0 ? ": " : "", d->why);
}

/* IDENTIFY's text: two characters a word, the first in its high byte; blanks at its ends gone */
static char*
text(Sd *d, int w, int nw, char *s)
{
	char *p;
	int i, c;

	p = s;
	for(i = 0; i < 2*nw; i++){
		c = i & 1 ? d->id[w + i/2] & 0xff : d->id[w + i/2]>>8;
		if(c == 0 || (c == ' ' && p == s))
			continue;
		*p++ = c < ' ' || c > '~' ? '?' : c;
	}
	while(p > s && p[-1] == ' ')
		p--;
	*p = 0;
	return s;
}

static void
line(char *what, char *s)
{
	if(s[0] != 0)
		print("%-12s %s\n", what, s);
}

/* a SATA generation's speed */
static char*
speed(int g)
{
	static char *s[] = {"1.5", "3", "6"};

	return g >= 1 && g <= 3 ? s[g-1] : "?";
}

static void
identity(Sd *d)
{
	char s[128], t[32];
	uint phys;
	int g, now;
	u16 *id;

	id = d->id;
	diskspace(t, sizeof t, d->nsect*d->secsize);
	if(!d->hasid){
		line("model", d->model);
		print("%-12s %s, %llu sectors of %u bytes\n", "size", t, d->nsect, d->secsize);
		return;
	}
	line("model", text(d, 27, 20, s));
	line("serial", text(d, 10, 10, s));
	line("firmware", text(d, 23, 4, s));
	print("%-12s %s, %llu sectors of %u bytes", "size", t, d->nsect, d->secsize);
	/* word 106: 2^n of these to one of the disk's own */
	if((id[106] & 0xe000) == 0x6000 && (id[106] & 15) != 0){
		phys = d->secsize << (id[106] & 15);
		print(", %u inside", phys);
	}
	print("\n");
	if(id[217] == 1)
		line("kind", "solid state");
	else if(id[217] > 0x400 && id[217] < 0xffff)
		print("%-12s turns, %d rpm\n", "kind", id[217]);
	/* words 76 and 77: the speeds it can do, a bit each, and the one it's at */
	if(id[76] != 0 && id[76] != 0xffff){
		g = id[76] & 1<<3 ? 3 : id[76] & 1<<2 ? 2 : id[76] & 1<<1 ? 1 : 0;
		now = id[77] == 0xffff ? 0 : id[77]>>1 & 7;
		if(g != 0 && now != 0)
			print("%-12s SATA, %s Gb/s of %s\n", "link", speed(now), speed(g));
		else if(g != 0)
			print("%-12s SATA, %s Gb/s\n", "link", speed(g));
	}
	if((id[83] & 0xc000) == 0x4000 && (id[82] & 1<<5))
		line("write cache", id[85] & 1<<5 ? "on" : "off");
}

static Attr*
attr(Sd *d, int id)
{
	Attr *a;

	for(a = d->attr; a < d->attr + d->nattr; a++)
		if(a->id == id)
			return a;
	return nil;
}

/* an attribute's count; what's above its low 32 bits is often something else */
static uint
count(Attr *a)
{
	return a != nil ? (uint)a->raw : 0;
}

static char*
s(uint n)
{
	return n == 1 ? "" : "s";
}

/* the few attributes that mean the same on every disk */
static void
wear(Sd *d)
{
	Attr *a, *b;

	if((a = attr(d, 194)) != nil || (a = attr(d, 190)) != nil)
		if((a->raw & 0xff) != 0)
			print("%-12s %d C\n", "temperature", (signed char)(a->raw & 0xff));
	a = attr(d, 9);
	b = attr(d, 12);
	if(a != nil && b != nil)
		print("%-12s %u hour%s, turned on %u time%s\n", "used", count(a), s(count(a)), count(b), s(count(b)));
	else if(a != nil)
		print("%-12s %u hour%s\n", "used", count(a), s(count(a)));
	if(attr(d, 5) != nil || attr(d, 197) != nil || attr(d, 198) != nil)
		print("%-12s %u replaced, %u waiting, %u lost\n", "bad sectors",
			count(attr(d, 5)), count(attr(d, 197)), count(attr(d, 198)));
}

static char*
state(Attr *a)
{
	if(a->limit == 0)
		return "";
	if(a->value <= a->limit)
		return a->flags & Prefail ? ": FAILING" : ": worn out";
	if(a->worst <= a->limit)
		return ": has been past its limit";
	return "";
}

static void
attributes(Sd *d)
{
	char *name;
	Attr *a;
	uint i;

	if(d->nattr == 0)
		return;
	print("# id value worst limit             raw  what\n");
	for(a = d->attr; a < d->attr + d->nattr; a++){
		name = "its maker's own";
		for(i = 0; i < nelem(names); i++)
			if(names[i].id == a->id)
				name = names[i].name;
		print("%4d %5d %5d %5d %15llu  %s%s\n", a->id, a->value, a->worst, a->limit, a->raw, name, state(a));
	}
}

static void
full(Sd *d)
{
	Attr *a;

	identity(d);
	if(d->health == Unknown)
		print("%-12s not known: %s\n", "health", d->why[0] != 0 ? d->why : "the disk doesn't keep track");
	else
		line("health", health(d));
	if(d->badsum)
		print("# what follows may be wrong: its checksum is\n");
	for(a = d->attr; a < d->attr + d->nattr; a++)
		if(!aflag && state(a)[0] != 0){
			print("# an attribute is or was past its limit: disk/sd -a %s\n", d->name);
			break;
		}
	wear(d);
	if(aflag)
		attributes(d);
}

/* sdC2 before sdC10 */
static int
before(char *a, char *b)
{
	if(strlen(a) != strlen(b))
		return strlen(a) < strlen(b);
	return strcmp(a, b) < 0;
}

/* every disk /dev has, by name */
static int
disks(char **v)
{
	char *t;
	Dir *d;
	int fd, n, j;
	long k;

	if((fd = open("/dev", OREAD)) < 0)
		sysfatal("/dev: %r");
	n = 0;
	while((k = dirread(fd, &d)) > 0){
		for(long i = 0; i < k; i++){
			if(strncmp(d[i].name, "sd", 2) != 0 || (d[i].mode & DMDIR) == 0 || n == Maxdisk)
				continue;
			if((v[n] = strdup(d[i].name)) == nil)
				sysfatal("no memory");
			for(j = n++; j > 0 && before(v[j], v[j-1]); j--){
				t = v[j];
				v[j] = v[j-1];
				v[j-1] = t;
			}
		}
		free(d);
	}
	close(fd);
	return n;
}

void
main(int argc, char *argv[])
{
	char *all[Maxdisk];
	static Sd d;
	int i, n;

	ARGBEGIN{
	case 'a':
		aflag = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc == 0){
		if(aflag)
			usage();
		n = disks(all);
		for(i = 0; i < n; i++)
			if(readdisk(&d, all[i]) == 0)
				brief(&d);
	}
	for(i = 0; i < argc; i++){
		if(argc > 1)
			print("%s%s:\n", i > 0 ? "\n" : "", argv[i]);
		if(readdisk(&d, argv[i]) == 0)
			full(&d);
	}
	exits(failing ? "failing" : trouble ? "errors" : nil);
}
