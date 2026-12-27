#include <u.h>
#include <libc.h>
#include <flate.h>

/*
 * inst: install Torch on a disk (docs/storage.md, "Installing"; inst(8)).
 *
 *	inst			the disks, their partitions and their free space
 *	inst [-s size] [-u uuid] disk	all of it, once its name is typed back
 *	inst [-s size] [-u uuid] disk free	the largest free space in its GPT
 *
 * A GPT with esp (FAT32) and hearth, or hearth beside the ESP the disk has;
 * mkfat and mkhearth make them, from /dev/boot/root.tar, the boot image;
 * the kernel and the modules from /dev/boot and Limine from /lib/limine go
 * on the ESP, with a limine.conf saying root=hearth:UUID. For BIOS, Limine's
 * boot sector goes in sector 0 and its stage 2 after the primary GPT's
 * entries, before the first MiB, which the GPT keeps from partitions: so a
 * BIOS reads only the start of the disk (stages()).
 * Layouts: the UEFI specification, 2.10, section 5.
 */

enum {
	Sect	= 512,
	Mib	= 2048,		/* sectors */
	Entsize	= 128,
	Arraysect = 32,		/* the entries' sectors: 128 of them, as everyone makes it */
	Maxent	= Arraysect*Sect/Entsize,
	Stagesect = 2 + Arraysect,	/* where stage 2 goes, the primary GPT's entries behind it */
	Blobmax	= 128*1024,	/* Limine's boot sector and stage 2, at most */
	Npart	= 16,		/* #S shows this many partitions of a disk */
	Knamelen = 28,		/* and names them in fewer bytes than this */
	Confmax	= 16*1024,	/* another system's limine.conf, at most */
	Espbig	= 256*Mib,
	Espsmall = 40*Mib,	/* on a disk under 2 GB: FAT32 with a cluster a sector needs 33 MB */
	Hearthmin = 64*Mib,	/* the boot image's tree, and room */
	Bufsize	= 64*1024,
};

typedef struct Part Part;
typedef struct Disk Disk;
typedef struct Stages Stages;

struct Part {
	int	slot;		/* the entry's index, from 0 */
	uchar	e[Entsize];
	uvlong	first, last;	/* sectors, last included */
	int	esp;
	int	dup;
	char	name[32];	/* the file #S makes of it */
};

struct Disk {
	char	name[32];	/* sdU0 */
	char	dir[48];	/* /dev/sdU0 */
	char	model[64];
	uvlong	nsect;
	int	secsize;
	int	fd;		/* its data */
	int	table;		/* 0 none, 'm' an MBR, 'g' a good GPT */
	uchar	mbr[Sect];
	uchar	hdr[Sect];	/* the primary GPT's header */
	uvlong	firstuse, lastuse;
	uchar	raw[Maxent*Entsize];	/* the GPT's first entries as they are, kept in a new one */
	int	maxslot;	/* the last entry used, or -1 */
	Part	part[Maxent];	/* those #S makes partitions of: inside the usable sectors */
	int	npart;
};

/* Limine's BIOS stages, and where stage 2's two halves go (stages()) */
struct Stages {
	uchar	*blob;		/* its boot sector, then stage 2; nil if this system has none */
	long	n2;		/* stage 2's bytes */
	long	sizea, sizeb;	/* its halves, as the boot sector reads them */
	uvlong	loca, locb;	/* their places on the disk, in bytes */
	int	ingpt;		/* after the two GPTs' entries, which keep nent */
	int	nent;		/* entries in each GPT */
};

static uchar espguid[16] = {	/* C12A7328-F81F-11D2-BA4B-00A0C93EC93B, as stored */
	0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B,
};
static uchar hearthguid[16] = {	/* F31A4727-2183-4AEA-81F7-09AA8D8E73DC, Torch's (storage.md) */
	0x27, 0x47, 0x1A, 0xF3, 0x83, 0x21, 0xEA, 0x4A, 0x81, 0xF7, 0x09, 0xAA, 0x8D, 0x8E, 0x73, 0xDC,
};

static char srvname[32];
static int mounted;

static noreturn void
usage(void)
{
	fprint(2, "usage: inst [-s size] [-u uuid] [disk [free]]\n");
	exits("usage");
}

static noreturn void
fail(char *fmt, ...)
{
	char buf[256];
	va_list a;

	va_start(a, fmt);
	vsnprint(buf, sizeof buf, fmt, a);
	va_end(a);
	fprint(2, "inst: %s\n", buf);
	if(mounted)
		unmount(nil, "/n/boot");
	if(srvname[0] != 0)
		remove(srvname);
	exits(buf);
}

static u32
get32(uchar *p)
{
	return p[0] | p[1]<<8 | p[2]<<16 | (u32)p[3]<<24;
}

static uvlong
get64(uchar *p)
{
	return get32(p) | (uvlong)get32(p+4) << 32;
}

static void
put16(uchar *p, u32 v)
{
	p[0] = v;
	p[1] = v>>8;
}

static void
put32(uchar *p, u32 v)
{
	put16(p, v);
	put16(p+2, v>>16);
}

static void
put64(uchar *p, uvlong v)
{
	put32(p, v);
	put32(p+4, v>>32);
}

static vlong
size(char *s)
{
	char *e;
	vlong n, mul;

	n = strtol(s, &e, 10);
	mul = 1;
	switch(*e){
	case 'k': case 'K': mul = 1024; e++; break;
	case 'm': case 'M': mul = 1024*1024; e++; break;
	case 'g': case 'G': mul = 1024*1024*1024; e++; break;
	}
	if(e == s || *e != 0 || n <= 0 || n > (1LL<<50)/mul)
		usage();
	return n*mul;
}

static void
random(uchar *p, int n)
{
	int fd;

	if((fd = open("/dev/random", OREAD)) < 0 || read(fd, p, n) != n)
		fail("/dev/random: %r");
	close(fd);
}

/* a version 4 UUID, in the order mkhearth and root=hearth: read one */
static void
uuid(uchar *u, char *s, int n)
{
	random(u, 16);
	u[6] = (u[6] & 0x0F) | 0x40;
	u[8] = (u[8] & 0x3F) | 0x80;
	snprint(s, n, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
		u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
}

/* one given: as mkhearth reads it, 32 hex digits with dashes anywhere */
static void
uuidarg(char *s, char *out, int n)
{
	char *p;
	int k;

	k = 0;
	for(p = s; *p != 0; p++)
		if((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'))
			k++;
		else if(*p != '-')
			usage();
	if(k != 32 || strlen(s) >= (usize)n)
		usage();
	strcpy(out, s);
}

static void
rd(Disk *d, void *buf, long n, uvlong sect)
{
	if(pread(d->fd, buf, n, sect*Sect) != n)
		fail("%s: reading sector %llu: %r", d->name, sect);
}

static void
wr(Disk *d, void *buf, long n, uvlong sect)
{
	if(pwrite(d->fd, buf, n, sect*Sect) != n)
		fail("%s: writing sector %llu: %r", d->name, sect);
}

static void
ctl(Disk *d, char *msg)
{
	char path[64];
	int fd;

	snprint(path, sizeof path, "%s/ctl", d->dir);
	if((fd = open(path, OWRITE)) < 0 || write(fd, msg, strlen(msg)) != (long)strlen(msg))
		fail("%s: %s: %r", path, msg);
	close(fd);
}

/* as #S has it (sdpart.c): a plain file name, not ctl, data or p and digits */
static int
nameok(char *s)
{
	char *p;

	if(!(*s >= 'a' && *s <= 'z') && !(*s >= 'A' && *s <= 'Z') && !(*s >= '0' && *s <= '9'))
		return 0;
	for(p = s; *p != 0; p++)
		if(!(*p >= 'a' && *p <= 'z') && !(*p >= 'A' && *p <= 'Z') && !(*p >= '0' && *p <= '9')
		&& *p != '.' && *p != '-' && *p != '_')
			return 0;
	if(strcmp(s, "ctl") == 0 || strcmp(s, "data") == 0)
		return 0;
	if(s[0] == 'p' && s[1] != 0){
		for(p = s+1; *p >= '0' && *p <= '9'; p++)
			;
		if(*p == 0)
			return 0;
	}
	return 1;
}

/* the files #S makes of the first Npart partitions, in the order of their entries */
static void
nameparts(Disk *d)
{
	Part *p, *q;
	int i, r, dup;

	for(p = d->part; p < d->part + d->npart; p++){
		for(i = 0; i < 36; i++){
			r = p->e[56+2*i] | p->e[57+2*i] << 8;
			if(r == 0)
				break;
			if(r > 0x7F || i >= Knamelen-1){
				i = 0;
				break;
			}
			p->name[i] = r;
		}
		p->name[i] = 0;
		if(!nameok(p->name))
			p->name[0] = 0;
		if(p->name[0] == 0 && p->esp)
			strcpy(p->name, "esp");
	}
	/* every duplicate found before any is renamed, as the kernel does */
	for(p = d->part; p < d->part + d->npart && p < d->part + Npart; p++){
		dup = 0;
		for(q = d->part; q < d->part + d->npart && q < d->part + Npart; q++)
			if(q != p && p->name[0] != 0 && strcmp(p->name, q->name) == 0)
				dup = 1;
		p->dup = dup;
	}
	for(p = d->part; p < d->part + d->npart && p < d->part + Npart; p++)
		if(p->name[0] == 0 || p->dup)
			snprint(p->name, sizeof p->name, "p%d", p->slot + 1);
}

/* a GPT at lba whose header and entries are whole: 1, and its partitions in d */
static int
readgpt(Disk *d, uvlong lba)
{
	uchar h[Sect], *a;
	Part *p;
	u32 hsize, crc, nent, esize;
	uvlong ents;
	long n;
	int i;

	rd(d, h, Sect, lba);
	if(memcmp(h, "EFI PART", 8) != 0)
		return 0;
	hsize = get32(h+12);
	if(hsize < 92 || hsize > Sect)
		return 0;
	crc = get32(h+16);
	put32(h+16, 0);
	if(crc32(0, h, hsize) != crc || get64(h+24) != lba)
		return 0;
	put32(h+16, crc);
	ents = get64(h+72);
	nent = get32(h+80);
	esize = get32(h+84);
	if(esize != Entsize || nent > 1024 || ents + (nent*esize + Sect-1)/Sect > d->nsect)
		return 0;
	n = nent*esize;
	if((a = malloc(n + Sect)) == nil)
		fail("no memory");
	rd(d, a, (n + Sect-1) / Sect * Sect, ents);
	if(crc32(0, a, n) != get32(h+88)){
		free(a);
		return 0;
	}
	memmove(d->hdr, h, Sect);
	d->firstuse = get64(h+40);
	d->lastuse = get64(h+48);
	d->npart = 0;
	d->maxslot = -1;
	memmove(d->raw, a, (nent < Maxent ? nent : Maxent) * Entsize);
	for(i = 0; i < (int)nent; i++){
		if(memcmp(a + i*esize, (uchar[16]){0}, 16) == 0)
			continue;
		d->maxslot = i;
		if(i >= Maxent)
			continue;
		p = &d->part[d->npart];
		memset(p, 0, sizeof *p);
		p->slot = i;
		memmove(p->e, a + i*esize, Entsize);
		p->first = get64(p->e+32);
		p->last = get64(p->e+40);
		p->esp = memcmp(p->e, espguid, 16) == 0;
		/* #S leaves out what's outside the usable sectors (sdpart.c): no name, no place among its 16 */
		if(p->first <= p->last && p->first >= d->firstuse && p->last <= d->lastuse)
			d->npart++;
	}
	free(a);
	nameparts(d);
	return 1;
}

static void
opendisk(Disk *d, char *name)
{
	char buf[1024], *line[32], *f[4];
	int fd, n, nl, i;

	memset(d, 0, sizeof *d);
	snprint(d->name, sizeof d->name, "%s", name);
	snprint(d->dir, sizeof d->dir, "/dev/%s", name);
	snprint(buf, sizeof buf, "%s/ctl", d->dir);
	if((fd = open(buf, OREAD)) < 0)
		fail("%s: %r", buf);
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if(n < 0)
		fail("%s/ctl: %r", d->dir);
	buf[n] = 0;
	nl = getfields(buf, line, nelem(line), 1, "\n");
	for(i = 0; i < nl; i++){
		if(strncmp(line[i], "# model ", 8) == 0)
			snprint(d->model, sizeof d->model, "%s", line[i] + 8);
		else if(strncmp(line[i], "# sectors ", 10) == 0 && tokenize(line[i] + 10, f, 4) == 2){
			d->nsect = strtol(f[0], nil, 10);
			d->secsize = atoi(f[1]);
		}
	}
	snprint(buf, sizeof buf, "%s/data", d->dir);
	if((d->fd = open(buf, OREAD)) < 0)
		fail("%s: %r", buf);
	if(d->secsize != Sect || d->nsect < 64)
		return;
	rd(d, d->mbr, Sect, 0);
	if(d->mbr[510] != 0x55 || d->mbr[511] != 0xAA)
		return;
	d->table = 'm';
	for(i = 0; i < 4; i++)
		if(d->mbr[446 + 16*i + 4] == 0xEE){
			d->table = readgpt(d, 1) ? 'g' : 'b';
			break;
		}
}

static void
sizestr(char *s, int n, uvlong sect)
{
	uvlong b;

	b = sect*Sect;
	if(b >= 10ULL<<30)
		snprint(s, n, "%llu GB", b>>30);
	else
		snprint(s, n, "%llu MB", b>>20);
}

static int
bystart(const void *a, const void *b)
{
	const Part *p, *q;

	p = a;
	q = b;
	return p->first < q->first ? -1 : p->first > q->first;
}

/* the largest free space between the partitions, in whole MiB: 0 if none */
static uvlong
freespace(Disk *d, uvlong *first)
{
	Part sorted[Maxent];
	uvlong cur, end, best;
	int i;

	memmove(sorted, d->part, d->npart * sizeof sorted[0]);
	qsort(sorted, d->npart, sizeof sorted[0], bystart);
	best = 0;
	cur = (d->firstuse + Mib-1) / Mib * Mib;
	for(i = 0; i <= d->npart; i++){
		end = i < d->npart ? sorted[i].first : (d->lastuse + 1) / Mib * Mib;
		if(end > cur && end - cur > best){
			best = end - cur;
			*first = cur;
		}
		if(i < d->npart && sorted[i].last + 1 > cur)
			cur = (sorted[i].last + 1 + Mib-1) / Mib * Mib;
	}
	return best;
}

static void
list(void)
{
	Dir *dirs;
	Disk d;
	long n, i;
	int fd, j;
	uvlong first, nfree;
	char s[32], t[32];

	if((fd = open("/dev", OREAD)) < 0)
		fail("/dev: %r");
	n = dirread(fd, &dirs);
	close(fd);
	for(i = 0; i < n; i++){
		if(strncmp(dirs[i].name, "sd", 2) != 0 || (dirs[i].mode & DMDIR) == 0)
			continue;
		opendisk(&d, dirs[i].name);
		sizestr(s, sizeof s, d.nsect);
		print("%s\t%s, %s", d.name, d.model, s);
		switch(d.table){
		case 0:
			print(", empty\n");
			break;
		case 'm':
			print(", an MBR\n");
			break;
		case 'b':
			print(", a GPT that's damaged\n");
			break;
		default:
			print("\n");
			for(j = 0; j < d.npart; j++){
				sizestr(s, sizeof s, d.part[j].last - d.part[j].first + 1);
				print("\t%s\t%s\n", j < Npart ? d.part[j].name : "-", s);
			}
			if((nfree = freespace(&d, &first)) >= Mib){
				sizestr(t, sizeof t, nfree);
				print("\tfree\t%s\n", t);
			}
		}
		close(d.fd);
	}
	free(dirs);
}

/* a program, waited for: inst fails with it */
static void
run(char **argv)
{
	Waitmsg *w;
	int pid;

	switch(pid = fork()){
	case -1:
		fail("fork: %r");
	case 0:
		exec(argv[0], argv);
		fprint(2, "inst: %s: %r\n", argv[0]);
		exits("exec");
	}
	while((w = wait()) != nil){
		if(w->pid == pid){
			if(w->msg[0] != 0)
				fail("%s: %s", argv[0], w->msg);
			free(w);
			return;
		}
		free(w);
	}
	fail("%s: lost", argv[0]);
}

static void
copy(char *from, char *to)
{
	char *buf;
	int in, out;
	long n;

	if((in = open(from, OREAD)) < 0)
		fail("%s: %r", from);
	if((out = create(to, OWRITE, 0664)) < 0)
		fail("%s: %r", to);
	if((buf = malloc(Bufsize)) == nil)
		fail("no memory");
	while((n = read(in, buf, Bufsize)) > 0)
		if(write(out, buf, n) != n)
			fail("%s: %r", to);
	if(n < 0)
		fail("%s: %r", from);
	free(buf);
	close(in);
	if(fsync(out) < 0)
		fail("%s: %r", to);
	close(out);
}

static int
exists(char *path)
{
	Dir d;

	return dirstat(path, &d) >= 0;
}

static void
mkdir(char *path)
{
	int fd;

	if(exists(path))
		return;
	if((fd = create(path, OREAD, DMDIR|0775)) < 0)
		fail("%s: %r", path);
	close(fd);
}

static void
writefile(char *path, char *s)
{
	int fd;

	if((fd = create(path, OWRITE, 0664)) < 0)
		fail("%s: %r", path);
	if(write(fd, s, strlen(s)) != (long)strlen(s) || fsync(fd) < 0)
		fail("%s: %r", path);
	close(fd);
}

/* the kernel and modules to the ESP at /n/boot, Limine, and its configuration */
static void
bootfiles(char *uuid, int newesp)
{
	Dir *dirs;
	char *conf, *old, *s, *e, *efi, from[128], to[128];
	long n, i;
	int fd, k, ours;

	mkdir("/n/boot/boot");
	mkdir("/n/boot/boot/limine");
	if(!exists("/dev/boot/torch"))
		fail("/dev/boot/torch: no kernel to install: the loader didn't say where it was");
	if((old = mallocz(Confmax, 1)) == nil || (conf = malloc(2*Confmax)) == nil)
		fail("no memory");
	ours = 1;
	if(!newesp && exists("/n/boot/boot/limine/limine.conf")){
		/* another's: Torch's entry is put in it, in place of one there was; one inst made is made again */
		if((fd = open("/n/boot/boot/limine/limine.conf", OREAD)) < 0 || (k = read(fd, old, Confmax)) < 0)
			fail("/n/boot/boot/limine/limine.conf: %r");
		close(fd);
		if(k == Confmax)
			fail("/n/boot/boot/limine/limine.conf: too long");
		old[k] = 0;
		ours = strncmp(old, "# inst\n", 7) == 0;
		s = strncmp(old, "/Torch\n", 7) == 0 ? old : strstr(old, "\n/Torch\n");
		if(s != nil){
			if(*s == '\n')
				s++;
			e = strstr(s + 1, "\n/");	/* the next entry */
			if(e != nil)
				memmove(s, e+1, strlen(e+1) + 1);
			else
				*s = 0;
		}
	}
	k = 0;
	if(ours)
		k = snprint(conf, 2*Confmax, "# inst\ntimeout: 0\n");
	else
		k = snprint(conf, 2*Confmax, "%s", old);
	k += snprint(conf + k, 2*Confmax - k, "\n/Torch\n    protocol: limine\n    path: boot():/boot/torch\n");
	if((fd = open("/dev/boot", OREAD)) < 0)
		fail("/dev/boot: %r");
	n = dirread(fd, &dirs);
	close(fd);
	for(i = 0; i < n; i++){
		snprint(from, sizeof from, "/dev/boot/%s", dirs[i].name);
		snprint(to, sizeof to, "/n/boot/boot/%s", dirs[i].name);
		copy(from, to);
		if(strcmp(dirs[i].name, "torch") != 0)
			k += snprint(conf + k, 2*Confmax - k, "    module_path: boot():/boot/%s\n", dirs[i].name);
	}
	free(dirs);
	snprint(conf + k, 2*Confmax - k, "    cmdline: root=hearth:%s\n", uuid);
	if(exists("/lib/limine/limine-bios.sys"))
		copy("/lib/limine/limine-bios.sys", "/n/boot/boot/limine/limine-bios.sys");
	copy("/sys/licence/third-party", "/n/boot/boot/licences.txt");
	writefile("/n/boot/boot/limine/limine.conf", conf);
	free(conf);
	free(old);
	/* Limine for UEFI under the name the firmware looks for on this architecture */
	efi = exists("/lib/limine/BOOTX64.EFI") ? "BOOTX64.EFI" : "BOOTAA64.EFI";
	snprint(from, sizeof from, "/lib/limine/%s", efi);
	snprint(to, sizeof to, "/n/boot/EFI/BOOT/%s", efi);
	mkdir("/n/boot/EFI");
	if(!exists(to)){
		mkdir("/n/boot/EFI/BOOT");
		copy(from, to);
	}else{
		mkdir("/n/boot/EFI/torch");
		snprint(to, sizeof to, "/n/boot/EFI/torch/%s", efi);
		copy(from, to);
		print("inst: the ESP starts another system by UEFI: choose \\EFI\\torch\\%s in the firmware's boot menu for Torch\n", efi);
	}
}

/* a new entry in slot of a, of type t, from first to last */
static void
entry(uchar *a, int slot, uchar *t, uvlong first, uvlong last, char *name)
{
	uchar *e;
	int i;

	e = a + slot*Entsize;
	memset(e, 0, Entsize);
	memmove(e, t, 16);
	random(e+16, 16);
	put64(e+32, first);
	put64(e+40, last);
	for(i = 0; name[i] != 0; i++)
		put16(e+56+2*i, name[i]);
}

/*
 * Limine's BIOS stages for d, if this system has them (AArch64's, UEFI
 * alone, hasn't). Stage 2 goes whole after the primary GPT's entries, its
 * halves one after the other, and the GPT's first usable sector moves to
 * the first MiB past it: so a BIOS needn't reach the end of the disk. The
 * boot sector is Limine's mended for BIOSes that lose CX (tools/mkimage.py,
 * limine_mend(); docs/log.md, 2026-12-26). Only if another system's partition is
 * inside the first MiB is it what `limine bios-install` does to a GPT disk
 * (third_party/limine/limine.c, "GPT embedding"): halves after both GPTs'
 * entries, each cut to the entries that fit before it.
 */
static void
stages(Disk *d, Stages *s)
{
	uchar *e;
	long nblob, k;
	int fd, i, lead;

	memset(s, 0, sizeof *s);
	s->nent = Maxent;
	if((fd = open("/lib/limine/limine-bios-hdd.bin", OREAD)) < 0)
		return;
	if((s->blob = mallocz(Blobmax + Sect, 1)) == nil)	/* stage 2 rounded up to sectors, zeros after it */
		fail("no memory");
	nblob = read(fd, s->blob, Blobmax);
	close(fd);
	if(nblob <= Sect || nblob >= Blobmax)
		fail("/lib/limine/limine-bios-hdd.bin: not Limine's stages");
	s->n2 = nblob - Sect;
	k = (s->n2 + Sect-1) / Sect;
	s->sizea = (k/2)*Sect + (k%2 ? Sect : 0);
	s->sizeb = (k/2)*Sect;
	lead = Stagesect + k <= Mib;
	for(i = 0; i < Maxent && lead; i++){
		e = d->raw + i*Entsize;
		if(memcmp(e, (uchar[16]){0}, 16) != 0 && get64(e+32) < Mib)
			lead = 0;
	}
	if(lead){
		s->loca = Stagesect*Sect;
		s->locb = s->loca + s->sizea;
		if(d->firstuse < Mib)
			d->firstuse = Mib;
		return;
	}
	s->ingpt = 1;
	s->loca = (Stagesect*Sect - s->sizea) & ~(uvlong)(Sect-1);
	s->locb = ((d->nsect - 1)*Sect - s->sizeb) & ~(uvlong)(Sect-1);
	s->nent = (s->loca/Sect - 2) * (Sect/Entsize);
}

static void
header(uchar *h, uchar *old, uvlong my, uvlong alt, uvlong first, uvlong last, uvlong ents, int nent, u32 crc)
{
	memset(h, 0, Sect);
	memmove(h, "EFI PART", 8);
	put32(h+8, 0x00010000);
	put32(h+12, 92);
	put64(h+24, my);
	put64(h+32, alt);
	put64(h+40, first);
	put64(h+48, last);
	if(old != nil)
		memmove(h+56, old+56, 16);	/* the disk's GUID */
	else
		random(h+56, 16);
	put64(h+72, ents);
	put32(h+80, nent);
	put32(h+84, Entsize);
	put32(h+88, crc);
	put32(h+16, crc32(0, h, 92));
}

void
main(int argc, char **argv)
{
	Disk d;
	Part *esp, *hearth;
	Stages st;
	uchar *a, mbr[Sect], h[Sect], u[16];
	char espfile[64], hearthfile[64], uuidstr[40], line[64], s[32], *args[16];
	vlong want;
	uvlong first, room, espfirst, esplast, hfirst, hlast, bents;
	long k;
	int whole, other, i, nent, slot, newesp;

	want = 0;
	uuidstr[0] = 0;
	ARGBEGIN{
	case 's': want = size(EARGF(usage())); break;
	case 'u': uuidarg(EARGF(usage()), uuidstr, sizeof uuidstr); break;
	default: usage();
	}ARGEND
	if(argc == 0){
		list();
		exits(nil);
	}
	if(argc > 2 || (argc == 2 && strcmp(argv[1], "free") != 0))
		usage();
	whole = argc == 1;
	rfork(RFNAMEG);		/* /n/boot is the ESP for inst alone */
	opendisk(&d, argv[0]);
	if(d.secsize != Sect)
		fail("%s: sectors of %d bytes: Limine's BIOS stages want 512", d.name, d.secsize);
	if(d.nsect < 128*Mib)
		fail("%s: too small: 128 MB at least", d.name);

	/* what goes where */
	esp = nil;
	other = 0;
	first = 0;
	if(whole){
		d.npart = 0;
		d.maxslot = -1;
		memset(d.raw, 0, sizeof d.raw);
		d.firstuse = 2 + Arraysect;
		d.lastuse = d.nsect - 2 - Arraysect;
	}else{
		if(d.table != 'g')
			fail("%s: no GPT that's whole to add to: inst %s takes the whole disk", d.name, d.name);
		if(get64(d.hdr+72) != 2 || get64(d.hdr+32) != d.nsect-1 || d.firstuse < 2 + Arraysect || d.lastuse > d.nsect - 2 - Arraysect)
			fail("%s: its GPT isn't where Limine's stage 2 can go beside it", d.name);
		for(i = 0; i < d.npart; i++){
			if(d.part[i].esp && esp == nil)
				esp = &d.part[i];
			else if(memcmp(d.part[i].e, hearthguid, 16) != 0)
				other = 1;
			if(strcmp(d.part[i].name, "hearth") == 0)
				fail("%s: has a partition called hearth already", d.name);
		}
	}
	stages(&d, &st);	/* before the room is found: it may move the first usable sector */
	if(d.maxslot >= st.nent)
		fail("%s: its GPT uses entry %d, and Limine's stage 2 leaves %d", d.name, d.maxslot + 1, st.nent);
	if(whole){
		first = Mib;
		room = (d.lastuse + 1) / Mib * Mib - first;
	}else
		room = freespace(&d, &first);
	newesp = esp == nil;
	espfirst = esplast = 0;
	if(newesp){
		espfirst = first;
		esplast = first + (d.nsect >= 2048*Mib ? Espbig : Espsmall) - 1;
		hfirst = esplast + 1;
	}else
		hfirst = first;
	hlast = first + room - 1;
	if(want > 0 && hfirst + (uvlong)(want/Sect + Mib-1) / Mib * Mib - 1 < hlast)
		hlast = hfirst + (uvlong)(want/Sect + Mib-1) / Mib * Mib - 1;
	if(room == 0 || hlast < hfirst || hlast - hfirst + 1 < Hearthmin)
		fail("%s: no room: Hearth wants 64 MB, and a new ESP %d MB", d.name, d.nsect >= 2048*Mib ? 256 : 40);
	nent = st.nent;
	bents = d.nsect - 1 - Arraysect;

	/* the table: every entry the disk had, used or not by #S, then Torch's */
	if((a = mallocz(Arraysect*Sect, 1)) == nil)
		fail("no memory");
	if(!whole)
		memmove(a, d.raw, nent*Entsize);
	if(newesp){
		for(slot = 0; slot < nent && memcmp(a + slot*Entsize, (uchar[16]){0}, 16) != 0; slot++)
			;
		if(slot >= nent)
			fail("%s: no entry free in its GPT", d.name);
		entry(a, slot, espguid, espfirst, esplast, "esp");
		d.part[d.npart] = (Part){.slot = slot, .first = espfirst, .last = esplast, .esp = 1};
		memmove(d.part[d.npart++].e, a + slot*Entsize, Entsize);
	}
	for(slot = 0; slot < nent && memcmp(a + slot*Entsize, (uchar[16]){0}, 16) != 0; slot++)
		;
	if(slot >= nent)
		fail("%s: no entry free in its GPT", d.name);
	entry(a, slot, hearthguid, hfirst, hlast, "hearth");
	d.part[d.npart] = (Part){.slot = slot, .first = hfirst, .last = hlast};
	memmove(d.part[d.npart++].e, a + slot*Entsize, Entsize);
	/* in the order of their entries, as #S names them */
	for(i = 1; i < d.npart; i++)
		for(k = i; k > 0 && d.part[k-1].slot > d.part[k].slot; k--){
			Part t = d.part[k];
			d.part[k] = d.part[k-1];
			d.part[k-1] = t;
		}
	nameparts(&d);
	esp = hearth = nil;
	for(i = 0; i < d.npart; i++){
		if(d.part[i].first == hfirst)
			hearth = &d.part[i];
		else if(d.part[i].esp && esp == nil && (newesp ? d.part[i].first == espfirst : 1))
			esp = &d.part[i];
	}
	for(i = 0; i < d.npart; i++)
		if((&d.part[i] == esp || &d.part[i] == hearth) && i >= Npart)
			fail("%s: has too many partitions for #S to show Torch's", d.name);
	snprint(espfile, sizeof espfile, "%s/%s", d.dir, esp->name);
	snprint(hearthfile, sizeof hearthfile, "%s/%s", d.dir, hearth->name);

	/* asked */
	sizestr(s, sizeof s, d.nsect);
	if(whole || other){
		if(whole)
			print("inst: everything on %s (%s, %s) will be lost.\n", d.name, d.model, s);
		else
			print("inst: %s (%s, %s) has another system's partitions; they'll be kept.\n", d.name, d.model, s);
		print("Type its name to go on: ");
		for(k = 0; k < (long)sizeof line - 1 && read(0, line + k, 1) == 1 && line[k] != '\n'; k++)
			;
		line[k] = 0;
		if(strcmp(line, d.name) != 0)
			fail("not installed");
	}

	/* the GPTs, Limine's stage 2 after the primary's entries (or after both's), and its boot sector before */
	close(d.fd);
	ctl(&d, "writable");
	snprint(line, sizeof line, "%s/data", d.dir);
	if((d.fd = open(line, ORDWR)) < 0)
		fail("%s: %r", line);
	header(h, whole ? nil : d.hdr, d.nsect-1, 1, d.firstuse, d.lastuse, bents, nent, crc32(0, a, nent*Entsize));
	memset(a + nent*Entsize, 0, Arraysect*Sect - nent*Entsize);
	if(st.ingpt)
		memmove(a + (st.locb - bents*Sect), st.blob + Sect + st.sizea, st.n2 - st.sizea);
	wr(&d, a, Arraysect*Sect, bents);
	wr(&d, h, Sect, d.nsect-1);
	memset(a + nent*Entsize, 0, Arraysect*Sect - nent*Entsize);
	if(st.ingpt)
		memmove(a + (st.loca - 2*Sect), st.blob + Sect, st.sizea);
	header(h, whole ? nil : d.hdr, 1, d.nsect-1, d.firstuse, d.lastuse, 2, nent, crc32(0, a, nent*Entsize));
	wr(&d, a, Arraysect*Sect, 2);
	wr(&d, h, Sect, 1);
	if(st.blob != nil && !st.ingpt)
		wr(&d, st.blob + Sect, st.sizea + st.sizeb, st.loca/Sect);
	if(whole){
		memset(mbr, 0, Sect);
		mbr[446+1] = 0x00;
		mbr[446+2] = 0x02;
		mbr[446+4] = 0xEE;
		mbr[446+5] = mbr[446+6] = mbr[446+7] = 0xFF;
		put32(mbr+446+8, 1);
		put32(mbr+446+12, d.nsect-1 > 0xFFFFFFFF ? 0xFFFFFFFF : d.nsect-1);
		mbr[510] = 0x55;
		mbr[511] = 0xAA;
	}else
		memmove(mbr, d.mbr, Sect);
	if(st.blob != nil){
		memmove(st.blob + 218, mbr + 218, 6);	/* what Limine's boot sector keeps: a disk's timestamp */
		memmove(st.blob + 440, mbr + 440, 70);	/* the disk's signature and the partition table */
		put16(st.blob + 0x1A4, st.sizea);
		put16(st.blob + 0x1A6, st.sizeb);
		put64(st.blob + 0x1A8, st.loca);
		put64(st.blob + 0x1B0, st.locb);
		wr(&d, st.blob, Sect, 0);
	}else
		wr(&d, mbr, Sect, 0);
	if(fsync(d.fd) < 0)
		fail("%s: %r", line);
	close(d.fd);
	ctl(&d, "partitions");

	/* the file systems */
	if(uuidstr[0] == 0)
		uuid(u, uuidstr, sizeof uuidstr);
	if(newesp){
		print("inst: %s: FAT\n", espfile);
		args[0] = "/bin/mkfat"; args[1] = "-t"; args[2] = "32"; args[3] = "-n"; args[4] = "torch"; args[5] = espfile; args[6] = nil;
		run(args);
	}
	print("inst: %s: Hearth, from the boot image\n", hearthfile);
	args[0] = "/bin/mkhearth"; args[1] = "-n"; args[2] = "main"; args[3] = "-u"; args[4] = uuidstr;
	args[5] = "-r"; args[6] = "/dev/boot/root.tar"; args[7] = hearthfile; args[8] = nil;
	run(args);
	snprint(s, sizeof s, "inst.%d", getpid());
	snprint(srvname, sizeof srvname, "/srv/%s", s);
	args[0] = "/bin/fatfs"; args[1] = "-s"; args[2] = s; args[3] = espfile; args[4] = "/n/boot"; args[5] = nil;
	run(args);
	mounted = 1;
	print("inst: %s: the kernel and Limine\n", espfile);
	bootfiles(uuidstr, newesp);
	unmount(nil, "/n/boot");
	mounted = 0;
	remove(srvname);
	srvname[0] = 0;
	ctl(&d, "readonly");		/* what the disk has kept, written */
	print("inst: Torch is on %s, root=hearth:%s\n", d.name, uuidstr);
	exits(nil);
}
