#include <u.h>
#include <libc.h>
#include <disk.h>

/*
 * disk/part: a disk's partition table, printed or changed (disk/part(8);
 * docs/storage.md, "Partitions").
 *
 *	disk/part disk				what's on it, and what's free
 *	disk/part [-t type] disk add name [size]
 *	disk/part disk del name
 *	disk/part disk name old new
 *	disk/part [-f] disk new			an empty GPT
 *	disk/part disk fix			both copies whole, and where they belong
 *
 * A disk is written only if its ctl says writable, as everything is. The
 * partitions that aren't changed stay as they are, for whoever has them
 * open too, so the disk Torch runs from can be changed.
 */

static Disk d;

/* a file of the disk's with a Hearth attached from it: hold() */
static struct {
	char	*fs;
	char	*file;
	Part	part;		/* slot 0 if it's no partition of a GPT's */
} held[32];
static uint nheld;

static noreturn void
usage(void)
{
	fprint(2, "usage: disk/part [-f] [-t type] disk [add name [size] | del name | name old new | new | fix]\n");
	exits("usage");
}

/* s in rc's quotes */
static char*
quoted(char *s)
{
	static char buf[2*sizeof ((Part*)nil)->label + 3];
	char *p;

	p = buf;
	*p++ = '\'';
	for(; *s != 0; s++)
		if((*p++ = *s) == '\'')
			*p++ = '\'';
	*p++ = '\'';
	*p = 0;
	return buf;
}

static void
row(char *file, uvlong n, uvlong first, uvlong last, char *type, char *label)
{
	char s[32];

	diskspace(s, sizeof s, n*d.secsize);
	print("%-10s %8s %12llu %12llu  %s%s%s\n", file, s, first, last, type, label != nil ? "  " : "",
		label != nil ? quoted(label) : "");
}

/* the four entries of an MBR, which Torch reads and never writes */
static void
listmbr(void)
{
	char file[8], type[8];
	uvlong first, n;
	uchar *e;
	int i;

	for(i = 0; i < 4; i++){
		e = d.mbr + 446 + 16*i;
		first = dget32(e+8);
		n = dget32(e+12);
		if(e[4] == 0 || n == 0)
			continue;
		/* an extended one has more inside, which #S doesn't follow */
		if(e[4] == 0x05 || e[4] == 0x0F || e[4] == 0x85)
			strcpy(file, "-");
		else
			snprint(file, sizeof file, "p%d", i+1);
		snprint(type, sizeof type, "%02x", e[4]);
		row(file, n, first, first+n-1, type, nil);
	}
}

static void
listgpt(void)
{
	char type[40], file[32];
	uvlong first, n;
	Part *p;
	int i;

	if(d.g.primary == Gbad)
		print("# the first copy of its GPT is damaged: disk/part %s fix writes it again\n", d.name);
	if(d.g.backup == Gbad)
		print("# the second copy of its GPT is damaged or can't be read: disk/part %s fix writes it again\n", d.name);
	if(d.g.backup == Gaway)
		print("# the second copy of its GPT isn't at the disk's end: disk/part %s fix puts it there\n", d.name);
	for(p = d.g.part; p < d.g.part + d.g.npart; p++){
		if(p->name[0] != 0)
			strcpy(file, p->name);
		else		/* #S has no file for it, but it's entry N all the same */
			snprint(file, sizeof file, "(p%d)", p->slot);
		row(file, p->first <= p->last ? p->last - p->first + 1 : 0, p->first, p->last,
			parttype(p->type, type, sizeof type), strcmp(p->label, p->name) != 0 && p->label[0] != 0 ? p->label : nil);
	}
	for(i = 0; (n = gptfree(&d, i, &first)) != 0; i++)
		row("-", n, first, first+n-1, "free", nil);
}

static void
list(void)
{
	static char *what[] = {
		[Tnone] = "no partition table",
		[Tboot] = "a boot sector and no partition table",
		[Tmbr] = "an MBR",
		[Tgpt] = "a GPT",
		[Tbad] = "a GPT, both its copies damaged",
	};
	char s[32];

	print("# %s: %s, %llu sectors of %d bytes, %s: %s\n", d.name, d.model, d.nsect, d.secsize,
		diskspace(s, sizeof s, d.nsect*d.secsize), what[d.table]);
	if(d.table == Tmbr)
		listmbr();
	else if(d.table == Tgpt)
		listgpt();
}

/* sectors, in whole MiB: 0 if s isn't a size */
static uvlong
size(char *s)
{
	uvlong n, mib;
	int shift;

	n = 0;
	for(; *s >= '0' && *s <= '9'; s++)
		if((n = n*10 + (*s - '0')) >= 1ULL<<40)
			return 0;
	shift = 0;
	switch(*s){
	case 'k': case 'K': shift = 10; s++; break;
	case 'm': case 'M': shift = 20; s++; break;
	case 'g': case 'G': shift = 30; s++; break;
	case 't': case 'T': shift = 40; s++; break;
	}
	if(*s != 0 || n >= 1ULL<<(62-shift))
		return 0;
	mib = 1<<20;
	return ((n<<shift) + mib-1) / mib * (mib/d.secsize);
}

/*
 * The files of the disk a Hearth is attached from, and what each is of the
 * table. #H knows a partition by the name it had when it was attached, so
 * no edit may take one away, move it, or change what #S calls it, whether
 * by its own name or by another's going (put). Taken from under it, the system
 * it's the root of would stop where it stands. Another program with
 * a partition open (fatfs) can't be seen from here.
 */
static void
hold(void)
{
	static char buf[16384];
	char *line, *next, *f[4], *dir, *in;
	Dir *files, at;
	long n, k, nfile;
	Part *p;
	int fd;

	if(d.ctl == nil || (fd = open("#H/ctl", OREAD)) < 0)
		return;
	for(n = 0; n < (long)sizeof buf - 1 && (k = read(fd, buf + n, sizeof buf - 1 - n)) > 0; n += k)
		;
	close(fd);
	buf[n] = 0;
	dir = smprint("/dev/%s", d.name);
	in = smprint("/%s/", d.name);
	if(dir == nil || in == nil)
		sysfatal("no memory");
	if((fd = open(dir, OREAD)) < 0 || (nfile = dirread(fd, &files)) < 0)
		sysfatal("%s: %r", dir);
	close(fd);
	for(line = buf; line != nil && *line != 0; line = next){
		if((next = strchr(line, '\n')) != nil)
			*next++ = 0;
		if(tokenize(line, f, nelem(f)) < 3 || strcmp(f[0], "attach") != 0)
			continue;
		if(dirstat(f[2], &at) < 0){
			if(strstr(f[2], in) != nil)
				sysfatal("%s: the file system %s was attached from %s, which isn't there: detach it first", d.name, f[1], f[2]);
			continue;
		}
		for(k = 0; k < nfile; k++)
			if(files[k].type == at.type && files[k].dev == at.dev && files[k].qid.path == at.qid.path)
				break;
		if(k == nfile)
			continue;
		if(nheld >= nelem(held))
			sysfatal("%s: too many file systems on it", d.name);
		held[nheld].fs = f[1];
		held[nheld].file = files[k].name;
		if(d.table == Tgpt)
			for(p = d.g.part; p < d.g.part + d.g.npart; p++)
				if(strcmp(p->name, files[k].name) == 0)
					held[nheld].part = *p;
		nheld++;
	}
	free(dir);
	free(in);
}

/* the table as it is now has them all where they were */
static void
checkheld(void)
{
	Part *p, *was;
	uint i;

	for(i = 0; i < nheld; i++){
		was = &held[i].part;
		for(p = d.g.part; p < d.g.part + d.g.npart; p++)
			if(p->slot == was->slot && p->first == was->first && p->last == was->last && strcmp(p->name, was->name) == 0)
				break;
		if(p == d.g.part + d.g.npart)
			sysfatal("/dev/%s/%s: the file system %s is on it", d.name, held[i].file, held[i].fs);
	}
}

static void
wantgpt(int fixing)
{
	if(d.table == Tgpt && (d.g.backup != Gaway || fixing))
		return;
	if(d.table == Tgpt)	/* an edit cut short would leave the only good copy where nothing looks for it */
		sysfatal("%s: the second copy of its GPT isn't at the disk's end: disk/part %s fix puts it there", d.name, d.name);
	if(d.table == Tbad)
		sysfatal("%s: both copies of its GPT are damaged", d.name);
	sysfatal("%s: no GPT to change: disk/part %s new makes one", d.name, d.name);
}

/* the table on the disk, and read again by the kernel */
static void
put(void)
{
	checkheld();
	if(gptwrite(&d) < 0)
		sysfatal("%s: %r", d.name);
	if(diskctl(&d, "partitions") < 0)
		sysfatal("%s: the table is written, but not read again: %r", d.name);
}

/* a name no other has: two the same, and #S would give neither theirs */
static void
newname(char *name)
{
	Part *p;

	if(!partnameok(name))
		sysfatal("%s: can't be a partition's name: letters, digits, . - and _, %d at most, and not p1 or another of the disk's files", name, Partname-1);
	for(p = d.g.part; p < d.g.part + d.g.npart; p++)
		if(strcmp(p->name, name) == 0 || strcmp(p->label, name) == 0)
			sysfatal("%s: has a partition called %s already", d.name, name);
}

static void
add(char *name, char *sz, char *type)
{
	uvlong want, n, first, at, most;
	uchar t[16];
	Part *p;
	int i, files;

	wantgpt(0);
	newname(name);
	if(type == nil)		/* those with a type of their own are called by it */
		type = strcmp(name, "esp") == 0 || strcmp(name, "hearth") == 0 || strcmp(name, "ash") == 0 ? name : "linux";
	if(strtotype(type, t) < 0)
		sysfatal("%s: %r", type);
	files = 0;
	for(p = d.g.part; p < d.g.part + d.g.npart; p++)
		files += p->name[0] != 0;
	if(files >= Npartfile)
		sysfatal("%s: has %d partitions, and #S shows no more", d.name, files);
	want = 0;
	if(sz != nil && (want = size(sz)) == 0)
		sysfatal("%s: not a size", sz);
	/* the first space it goes in, or all of the largest */
	first = most = 0;
	for(i = 0; (n = gptfree(&d, i, &at)) != 0; i++){
		if(want != 0 && n >= want){
			first = at;
			most = want;
			break;
		}
		if(want == 0 && n > most){
			first = at;
			most = n;
		}
	}
	if(most == 0)
		sysfatal("%s: no room", d.name);
	if(gptadd(&d, t, first, first+most-1, name) < 0)
		sysfatal("%s: %r", d.name);
	put();
}

static Part*
part(char *name)
{
	Part *p;

	wantgpt(0);
	if((p = gptpart(&d, name)) == nil)
		sysfatal("%s: %r", d.name);
	return p;
}

static void
del(char *name)
{
	Part *p;

	p = part(name);
	memset(d.g.a + (usize)(p->slot-1)*d.g.esize, 0, d.g.esize);
	if(gptparts(&d) < 0)
		sysfatal("%r");
	put();
}

static void
relabel(char *old, char *new)
{
	uchar *e;
	Part *p;
	int i;

	p = part(old);
	if(strcmp(p->label, new) == 0 && strcmp(p->name, new) == 0)
		return;
	newname(new);
	e = d.g.a + (usize)(p->slot-1)*d.g.esize + 56;
	memset(e, 0, 72);
	for(i = 0; new[i] != 0; i++)
		dput16(e + 2*i, new[i]);
	if(gptparts(&d) < 0)
		sysfatal("%r");
	put();
}

/* are the n sectors from sect on, as many of them as there are, all zeros? */
static int
zeros(uvlong sect, uvlong n)
{
	static uchar b[64*1024];
	uvlong k;
	usize i;

	if(n > d.nsect - sect)
		n = d.nsect - sect;
	for(; n > 0; n -= k, sect += k){
		k = sizeof b / d.secsize;
		if(k > n)
			k = n;
		if(diskrd(&d, b, k*d.secsize, sect) < 0)
			sysfatal("%s: %r", d.name);
		for(i = 0; i < k*d.secsize; i++)
			if(b[i] != 0)
				return 0;
	}
	return 1;
}

/* has the disk nothing in its first MiB nor its last, where file systems and tables say what they are? */
static int
blank(void)
{
	uvlong mib;

	mib = (1<<20) / d.secsize;
	return zeros(0, mib) && zeros(d.nsect > mib ? d.nsect - mib : 0, mib);
}

static void
new(int force)
{
	uchar *b;

	if(!force && (d.table == Tgpt ? d.g.npart > 0 : !blank()))
		sysfatal("%s: isn't empty: -f makes a new table all the same, and what's there is lost", d.name);
	if(nheld > 0)
		sysfatal("/dev/%s/%s: the file system %s is on it", d.name, held[0].file, held[0].fs);
	/* the MBR last: until it's there, the disk has what it had */
	if(gptnew(&d) < 0)
		sysfatal("%s: %r", d.name);
	if(gptwrite(&d) < 0)
		sysfatal("%s: %r", d.name);
	if((b = malloc(d.secsize)) == nil)
		sysfatal("no memory");
	gptmbr(&d, b);
	if(diskwr(&d, b, d.secsize, 0) < 0 || fsync(d.fd) < 0)
		sysfatal("%s: %r", d.name);
	free(b);
	if(diskctl(&d, "partitions") < 0)
		sysfatal("%s: the table is written, but not read again: %r", d.name);
}

/*
 * Both copies, from the one that's whole. A backup that isn't at the
 * disk's end (an image written to a bigger disk) goes there, and the
 * sectors up to it can be used.
 */
static void
fix(void)
{
	uvlong n, end;
	Part *p;
	Gpt *g;

	wantgpt(1);
	g = &d.g;
	end = d.nsect - 1;
	if(g->alt != end){
		n = ((uvlong)g->nent*g->esize + d.secsize-1) / d.secsize;
		/* Limine's stage 2 may have its other half between the entries and the header (inst.c, stages()) */
		if(g->alt > g->last && g->bents + n != g->alt)
			sysfatal("%s: something is kept beside its second copy, which can't be moved", d.name);
		if(end <= g->first + n)
			sysfatal("%s: too small for its GPT", d.name);
		for(p = g->part; p < g->part + g->npart; p++)
			if(p->last >= end - n)
				sysfatal("%s: entry %d ends past where the disk does", d.name, p->slot);
		g->alt = end;
		g->bents = end - n;
		g->last = g->bents - 1;
		if(gptparts(&d) < 0)
			sysfatal("%r");
	}
	put();
}

void
main(int argc, char **argv)
{
	char *type, *cmd;
	int force;

	type = nil;
	force = 0;
	ARGBEGIN{
	case 'f': force = 1; break;
	case 't': type = EARGF(usage()); break;
	default: usage();
	}ARGEND
	if(argc < 1)
		usage();
	cmd = argc > 1 ? argv[1] : nil;
	if((type != nil && (cmd == nil || strcmp(cmd, "add") != 0)) || (force && (cmd == nil || strcmp(cmd, "new") != 0)))
		usage();
	if(diskopen(&d, argv[0]) < 0)
		sysfatal("%s: %r", argv[0]);
	if(cmd == nil){
		list();
		exits(nil);
	}
	argc -= 2;
	argv += 2;
	if(diskwrite(&d) < 0)
		sysfatal("%s: %r", d.name);
	hold();
	if(strcmp(cmd, "add") == 0 && (argc == 1 || argc == 2))
		add(argv[0], argc == 2 ? argv[1] : nil, type);
	else if(strcmp(cmd, "del") == 0 && argc == 1)
		del(argv[0]);
	else if(strcmp(cmd, "name") == 0 && argc == 2)
		relabel(argv[0], argv[1]);
	else if(strcmp(cmd, "new") == 0 && argc == 0)
		new(force);
	else if(strcmp(cmd, "fix") == 0 && argc == 0)
		fix();
	else
		usage();
	exits(nil);
}
