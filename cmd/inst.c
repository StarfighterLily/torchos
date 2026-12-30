#include <u.h>
#include <libc.h>
#include <disk.h>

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
	Arraysect = 32,		/* the entries' sectors: 128 of them, as everyone makes it */
	Stagesect = 2 + Arraysect,	/* where stage 2 goes, the primary GPT's entries behind it */
	Blobmax	= 128*1024,	/* Limine's boot sector and stage 2, at most */
	Confmax	= 16*1024,	/* another system's limine.conf, at most */
	Espbig	= 256*Mib,
	Espsmall = 40*Mib,	/* on a disk under 2 GB: FAT32 with a cluster a sector needs 33 MB */
	Hearthmin = 64*Mib,	/* the boot image's tree, and room */
	Bufsize	= 64*1024,
};

typedef struct Stages Stages;

/* Limine's BIOS stages, and where stage 2's two halves go (stages()) */
struct Stages {
	uchar	*blob;		/* its boot sector, then stage 2; nil if this system has none */
	long	n2;		/* stage 2's bytes */
	long	sizea, sizeb;	/* its halves, as the boot sector reads them */
	uvlong	loca, locb;	/* their places on the disk, in bytes */
	int	ingpt;		/* after the two GPTs' entries, which keep nent */
	int	nent;		/* entries in each GPT, at most */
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

/* a version 4 UUID, in the order mkhearth and root=hearth: read one */
static void
uuid(uchar *u, char *s, int n)
{
	randombytes(u, 16);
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
wr(Disk *d, void *buf, long n, uvlong sect)
{
	if(diskwr(d, buf, n, sect) < 0)
		fail("%s: %r", d->name);
}

static void
ctl(Disk *d, char *msg)
{
	if(diskctl(d, msg) < 0)
		fail("%s: %s: %r", d->ctl, msg);
}

/* the largest free space between the partitions, in whole MiB: 0 if none */
static uvlong
freespace(Disk *d, uvlong *first)
{
	uvlong n, at, best;
	int i;

	best = 0;
	for(i = 0; (n = gptfree(d, i, &at)) != 0; i++)
		if(n > best){
			best = n;
			*first = at;
		}
	return best;
}

static void
list(void)
{
	Dir *dirs;
	Disk d;
	Part *p;
	long n, i;
	int fd;
	uvlong first, nfree;
	char s[32];

	if((fd = open("/dev", OREAD)) < 0)
		fail("/dev: %r");
	n = dirread(fd, &dirs);
	close(fd);
	for(i = 0; i < n; i++){
		if(strncmp(dirs[i].name, "sd", 2) != 0 || (dirs[i].mode & DMDIR) == 0)
			continue;
		if(diskopen(&d, dirs[i].name) < 0)
			fail("%s: %r", dirs[i].name);
		print("%s\t%s, %s", d.name, d.model, diskspace(s, sizeof s, d.nsect*d.secsize));
		switch(d.table){
		case Tnone:
			print(", empty\n");
			break;
		case Tboot:
		case Tmbr:
			print(", an MBR\n");
			break;
		case Tbad:
			print(", a GPT that's damaged\n");
			break;
		default:
			print("\n");
			for(p = d.g.part; p < d.g.part + d.g.npart; p++)
				print("\t%s\t%s\n", p->name[0] != 0 ? p->name : "-",
					diskspace(s, sizeof s, p->first <= p->last ? (p->last - p->first + 1)*d.secsize : 0));
			if((nfree = freespace(&d, &first)) != 0)
				print("\tfree\t%s\n", diskspace(s, sizeof s, nfree*d.secsize));
		}
		diskclose(&d);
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
	Part *p;
	long nblob, k;
	int fd, lead;

	memset(s, 0, sizeof *s);
	s->nent = Gptnent;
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
	for(p = d->g.part; p < d->g.part + d->g.npart; p++)
		if(p->first < Mib)
			lead = 0;
	if(lead){
		s->loca = Stagesect*Sect;
		s->locb = s->loca + s->sizea;
		if(d->g.first < Mib)
			d->g.first = Mib;
		return;
	}
	s->ingpt = 1;
	s->loca = (Stagesect*Sect - s->sizea) & ~(uvlong)(Sect-1);
	s->locb = ((d->nsect - 1)*Sect - s->sizeb) & ~(uvlong)(Sect-1);
	s->nent = (s->loca/Sect - 2) * (Sect/Gptent);
}

void
main(int argc, char **argv)
{
	Disk d;
	Part *esp, *hearth, *p;
	Stages st;
	Gpt *g;
	uchar *a, mbr[Sect], h[Sect], u[16];
	char espfile[64], hearthfile[64], uuidstr[40], line[64], s[32], *args[16];
	vlong want;
	uvlong first, room, espfirst, esplast, hfirst, hlast;
	long k;
	int whole, other, last, newesp;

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
	if(strchr(argv[0], '/') != nil)
		fail("%s: not a disk's name", argv[0]);
	if(diskopen(&d, argv[0]) < 0)
		fail("%s: %r", argv[0]);
	g = &d.g;
	if(d.secsize != Sect)
		fail("%s: sectors of %d bytes: Limine's BIOS stages want 512", d.name, d.secsize);
	if(d.nsect < 128*Mib)
		fail("%s: too small: 128 MB at least", d.name);

	/* what goes where */
	esp = nil;
	other = 0;
	first = 0;
	if(whole){
		if(gptnew(&d) < 0)
			fail("%s: %r", d.name);
	}else{
		if(d.table != Tgpt || g->primary != Gok || g->esize != Gptent)
			fail("%s: no GPT that's whole to add to: inst %s takes the whole disk", d.name, d.name);
		if(g->ents != 2 || g->alt != d.nsect-1 || g->first < 2 + Arraysect || g->last > d.nsect - 2 - Arraysect)
			fail("%s: its GPT isn't where Limine's stage 2 can go beside it", d.name);
		for(p = g->part; p < g->part + g->npart; p++){
			if(p->name[0] != 0 && memcmp(p->type, espguid, 16) == 0 && esp == nil)
				esp = p;
			else if(memcmp(p->type, hearthguid, 16) != 0)
				other = 1;
			if(strcmp(p->name, "hearth") == 0)
				fail("%s: has a partition called hearth already", d.name);
		}
	}
	stages(&d, &st);	/* before the room is found: it may move the first usable sector */
	last = g->npart > 0 ? g->part[g->npart-1].slot : 0;
	if(last > st.nent)
		fail("%s: its GPT uses entry %d, and Limine's stage 2 leaves %d", d.name, last, st.nent);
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

	/* the table: every entry the disk had, used or not by #S, then Torch's, in as many as st leaves */
	if((a = mallocz(Arraysect*Sect, 1)) == nil)
		fail("no memory");
	memmove(a, g->a, (g->nent < (u32)st.nent ? g->nent : (u32)st.nent) * Gptent);
	free(g->a);
	g->a = a;
	g->nent = st.nent;
	g->bents = d.nsect - 1 - Arraysect;
	if((newesp && gptadd(&d, espguid, espfirst, esplast, "esp") < 0) || gptadd(&d, hearthguid, hfirst, hlast, "hearth") < 0)
		fail("%s: %r", d.name);
	esp = hearth = nil;
	for(p = g->part; p < g->part + g->npart; p++){
		if(p->name[0] == 0)
			continue;
		if(p->first == hfirst)
			hearth = p;
		else if(memcmp(p->type, espguid, 16) == 0 && esp == nil && (!newesp || p->first == espfirst))
			esp = p;
	}
	if(esp == nil || hearth == nil)
		fail("%s: has too many partitions for #S to show Torch's", d.name);
	snprint(espfile, sizeof espfile, "/dev/%s/%s", d.name, esp->name);
	snprint(hearthfile, sizeof hearthfile, "/dev/%s/%s", d.name, hearth->name);

	/* asked */
	diskspace(s, sizeof s, d.nsect*Sect);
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
	ctl(&d, "writable");
	if(diskwrite(&d) < 0)
		fail("%s: %r", d.name);
	k = g->nent*Gptent;		/* past the entries, stage 2's half or nothing */
	if(st.ingpt)
		memmove(a + (st.locb - g->bents*Sect), st.blob + Sect + st.sizea, st.n2 - st.sizea);
	gptheader(&d, h, 1);
	wr(&d, a, Arraysect*Sect, g->bents);
	wr(&d, h, Sect, g->alt);
	memset(a + k, 0, Arraysect*Sect - k);
	if(st.ingpt)
		memmove(a + (st.loca - 2*Sect), st.blob + Sect, st.sizea);
	gptheader(&d, h, 0);
	wr(&d, a, Arraysect*Sect, 2);
	wr(&d, h, Sect, 1);
	if(st.blob != nil && !st.ingpt)
		wr(&d, st.blob + Sect, st.sizea + st.sizeb, st.loca/Sect);
	if(whole)
		gptmbr(&d, mbr);
	else
		memmove(mbr, d.mbr, Sect);
	if(st.blob != nil){
		memmove(st.blob + 218, mbr + 218, 6);	/* what Limine's boot sector keeps: a disk's timestamp */
		memmove(st.blob + 440, mbr + 440, 70);	/* the disk's signature and the partition table */
		dput16(st.blob + 0x1A4, st.sizea);
		dput16(st.blob + 0x1A6, st.sizeb);
		dput64(st.blob + 0x1A8, st.loca);
		dput64(st.blob + 0x1B0, st.locb);
		wr(&d, st.blob, Sect, 0);
	}else
		wr(&d, mbr, Sect, 0);
	if(fsync(d.fd) < 0)
		fail("%s: %r", d.name);
	close(d.fd);
	d.fd = -1;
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
