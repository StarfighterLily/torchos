#include <u.h>
#include <libc.h>
#include <flate.h>
#include "disk.h"

/*
 * The GPT (disk(2)): the UEFI specification, 2.10, section 5. A header in
 * sector 1 and its entries, usually from sector 2; and a second copy, its
 * header in the disk's last sector and its entries before that. What's
 * believed is what the kernel believes (kernel/port/sdpart.c): a GPT only
 * behind a protective MBR, the primary if it's whole, and else the backup.
 *
 * The two copies are never both being written (gptwrite), and the entries
 * stay where they are and as many as they are: a boot loader may have put
 * its own code after them (inst.c, stages()).
 */

enum {
	Hdrmin	= 92,		/* the header's size in revision 1.0 */
	Arraymax = 1024*1024,	/* the kernel looks at no more than this of the entries */
	Mbrgpt	= 0xEE,		/* the protective MBR's one partition */
};

uchar espguid[16] = {	/* C12A7328-F81F-11D2-BA4B-00A0C93EC93B, as stored */
	0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B,
};
uchar hearthguid[16] = {	/* F31A4727-2183-4AEA-81F7-09AA8D8E73DC, Torch's (storage.md) */
	0x27, 0x47, 0x1A, 0xF3, 0x83, 0x21, 0xEA, 0x4A, 0x81, 0xF7, 0x09, 0xAA, 0x8D, 0x8E, 0x73, 0xDC,
};
uchar ashguid[16] = {	/* 2E3B67D4-90E3-41D8-8F30-FC462A3E3610, Torch's too: an arena of Ash's */
	0xD4, 0x67, 0x3B, 0x2E, 0xE3, 0x90, 0xD8, 0x41, 0x8F, 0x30, 0xFC, 0x46, 0x2A, 0x3E, 0x36, 0x10,
};
uchar linuxguid[16] = {	/* 0FC63DAF-8483-4772-8E79-3D69D8477DE4, Linux filesystem data */
	0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47, 0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4,
};
static uchar dataguid[16] = {	/* EBD0A0A2-B9E5-4433-87C0-68B6B72699C7, Microsoft's basic data */
	0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44, 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7,
};
static uchar noguid[16];

static struct {
	char	*name;
	uchar	*guid;
} types[] = {
	{"esp", espguid},
	{"hearth", hearthguid},
	{"ash", ashguid},
	{"linux", linuxguid},
	{"data", dataguid},
};

/* where each of the text's 16 pairs of digits is among the bytes: the first three fields are stored low byte first */
static int guidorder[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};

char*
parttype(uchar *t, char *s, int n)
{
	int i, k;

	for(i = 0; i < (int)nelem(types); i++)
		if(memcmp(t, types[i].guid, 16) == 0){
			snprint(s, n, "%s", types[i].name);
			return s;
		}
	k = 0;
	for(i = 0; i < 16; i++)
		k += snprint(s+k, n-k, i == 4 || i == 6 || i == 8 || i == 10 ? "-%02X" : "%02X", t[guidorder[i]]);
	return s;
}

static int
hexdigit(int c)
{
	if(c >= '0' && c <= '9')
		return c - '0';
	if(c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if(c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

int
strtotype(char *s, uchar *t)
{
	int i, hi, lo;

	for(i = 0; i < (int)nelem(types); i++)
		if(strcmp(s, types[i].name) == 0){
			memmove(t, types[i].guid, 16);
			return 0;
		}
	for(i = 0; i < 16; i++){
		if((i == 4 || i == 6 || i == 8 || i == 10) && *s++ != '-')
			break;
		if((hi = hexdigit(s[0])) < 0 || (lo = hexdigit(s[1])) < 0)
			break;
		t[guidorder[i]] = hi<<4 | lo;
		s += 2;
	}
	if(i < 16 || *s != 0 || memcmp(t, noguid, 16) == 0){
		werrstr("no such type of partition");
		return -1;
	}
	return 0;
}

int
partnameok(char *s)
{
	char *p;

	if(!(*s >= 'a' && *s <= 'z') && !(*s >= 'A' && *s <= 'Z') && !(*s >= '0' && *s <= '9'))
		return 0;
	for(p = s; *p != 0; p++)
		if(!(*p >= 'a' && *p <= 'z') && !(*p >= 'A' && *p <= 'Z') && !(*p >= '0' && *p <= '9')
		&& *p != '.' && *p != '-' && *p != '_')
			return 0;
	if(p - s >= Partname || strcmp(s, "ctl") == 0 || strcmp(s, "data") == 0
	|| strcmp(s, "identify") == 0 || strcmp(s, "smart") == 0)
		return 0;
	/* p and digits are what #S calls those with no name it can use */
	if(s[0] == 'p' && s[1] != 0){
		for(p = s+1; *p >= '0' && *p <= '9'; p++)
			;
		if(*p == 0)
			return 0;
	}
	return 1;
}

/* the sectors g's entries take */
static uvlong
arraysect(Disk *d, Gpt *g)
{
	return ((uvlong)g->nent*g->esize + d->secsize-1) / d->secsize;
}

/* an entry's name, UTF-16, as UTF-8; what isn't a character, and half of a pair, as U+FFFD */
static void
getlabel(uchar *e, char *s)
{
	Rune r;
	int i;

	for(i = 0; i < 36; i++){
		r = e[56+2*i] | e[57+2*i]<<8;
		if(r == 0)
			break;
		if(r < 0x20 || r == 0x7F || (r >= 0xD800 && r < 0xE000))
			r = Runeerror;
		s += runetochar(s, &r);
	}
	*s = 0;
}

/* the files #S makes of the first of them inside the disk's usable sectors, by its own rules */
static void
nameparts(Gpt *g)
{
	Part *file[Npartfile], *p;
	int i, j, n, dup[Npartfile];

	n = 0;
	for(p = g->part; p < g->part + g->npart; p++){
		p->name[0] = 0;
		if(n < Npartfile && p->first <= p->last && p->first >= g->first && p->last <= g->last)
			file[n++] = p;
	}
	for(i = 0; i < n; i++)
		if(partnameok(file[i]->label))
			strcpy(file[i]->name, file[i]->label);
		else if(memcmp(file[i]->type, espguid, 16) == 0)
			strcpy(file[i]->name, "esp");
	for(i = 0; i < n; i++){
		dup[i] = file[i]->name[0] == 0;
		for(j = 0; j < n; j++)
			if(j != i && strcmp(file[i]->name, file[j]->name) == 0)
				dup[i] = 1;
	}
	for(i = 0; i < n; i++)
		if(dup[i])
			snprint(file[i]->name, sizeof file[i]->name, "p%d", file[i]->slot);
}

int
gptparts(Disk *d)
{
	Gpt *g;
	Part *p;
	uchar *e;
	int i, n;

	g = &d->g;
	n = 0;
	for(i = 0; i < (int)g->nent; i++)
		n += memcmp(g->a + (usize)i*g->esize, noguid, 16) != 0;
	free(g->part);
	g->npart = 0;
	if((g->part = mallocz((n+1) * sizeof *p, 1)) == nil){
		werrstr("no memory");
		return -1;
	}
	for(i = 0; i < (int)g->nent; i++){
		e = g->a + (usize)i*g->esize;
		if(memcmp(e, noguid, 16) == 0)
			continue;
		p = &g->part[g->npart++];
		p->slot = i + 1;
		memmove(p->type, e, 16);
		p->first = dget64(e+32);
		p->last = dget64(e+40);
		getlabel(e, p->label);
	}
	nameparts(g);
	return 0;
}

/* the copy whose header is at lba: 1 and g, or 0 if it isn't whole, or -1 */
static int
readcopy(Disk *d, uvlong lba, Gpt *g)
{
	uvlong bytes, n;
	u32 hsize, crc, ecrc;
	uchar *h;
	int r;

	memset(g, 0, sizeof *g);
	if((h = malloc(d->secsize)) == nil)
		goto Nomem;
	if(diskrd(d, h, d->secsize, lba) < 0){
		free(h);
		return -1;
	}
	r = 0;
	hsize = dget32(h+12);
	if(memcmp(h, "EFI PART", 8) != 0 || hsize < Hdrmin || hsize > (u32)d->secsize)
		goto Out;
	crc = dget32(h+16);
	dput32(h+16, 0);
	if(crc32(0, h, hsize) != crc || dget64(h+24) != lba)
		goto Out;
	g->alt = dget64(h+32);
	g->first = dget64(h+40);
	g->last = dget64(h+48);
	memmove(g->guid, h+56, 16);
	g->ents = dget64(h+72);
	g->nent = dget32(h+80);
	g->esize = dget32(h+84);
	ecrc = dget32(h+88);
	bytes = (uvlong)g->nent * g->esize;
	/* entries are 128 bytes times a power of two (5.3.2) */
	if(g->esize < Gptent || (g->esize & (g->esize-1)) != 0 || bytes > Arraymax || g->nent == 0
	|| g->ents >= d->nsect || arraysect(d, g) > d->nsect - g->ents || g->first > g->last || g->last >= d->nsect)
		goto Out;
	n = arraysect(d, g) * d->secsize;
	if((g->a = malloc(n)) == nil){
		free(h);
		goto Nomem;
	}
	if(diskrd(d, g->a, n, g->ents) < 0)
		r = -1;
	else if(crc32(0, g->a, bytes) == ecrc)
		r = 1;
	if(r != 1){
		free(g->a);
		g->a = nil;
	}
Out:
	free(h);
	return r;
Nomem:
	werrstr("no memory");
	return -1;
}

/*
 * How the backup of g, the primary, is, and where its entries are. A disk
 * whose end can't be read has a table all the same: the primary is good.
 */
static void
readbackup(Disk *d, Gpt *g)
{
	Gpt b;

	g->backup = Gbad;
	g->bents = g->last + 1;		/* where they'd be: right after the last sector partitions may have */
	if(g->alt <= g->last || g->alt >= d->nsect){
		g->backup = Gaway;
		return;
	}
	if(readcopy(d, g->alt, &b) == 1){
		if(b.nent == g->nent && b.esize == g->esize && b.ents > g->last && b.ents < g->alt){
			g->bents = b.ents;
			if(memcmp(b.guid, g->guid, 16) == 0 && b.first == g->first && b.last == g->last
			&& memcmp(b.a, g->a, (usize)g->nent*g->esize) == 0)
				g->backup = Gok;
		}
		free(b.a);
	}
	if(g->alt != d->nsect-1)
		g->backup = Gaway;
}

int
gptread(Disk *d)
{
	uchar *e;
	Gpt *g;
	int i, r, plain;

	d->table = Tnone;
	if(d->mbr[510] != 0x55 || d->mbr[511] != 0xAA)
		return 0;
	plain = 1;
	for(i = 0; i < 4; i++){
		e = d->mbr + 446 + 16*i;
		if((e[0] & 0x7F) != 0){		/* no MBR: FAT, on the whole disk, has the signature too */
			d->table = Tboot;
			return 0;
		}
		if(e[4] == Mbrgpt)
			plain = 0;
	}
	d->table = plain ? Tmbr : Tbad;
	if(plain || d->nsect < 3)
		return 0;
	g = &d->g;
	if((r = readcopy(d, 1, g)) < 0)
		return -1;
	if(r == 1)
		readbackup(d, g);
	else{
		if((r = readcopy(d, d->nsect-1, g)) <= 0)
			return r;
		g->primary = Gbad;
		g->bents = g->ents;
		g->ents = 2;		/* where it has to be, but for what's in none we've met: checked in room() */
		g->alt = d->nsect-1;
	}
	d->table = Tgpt;
	return gptparts(d);
}

int
gptnew(Disk *d)
{
	Gpt *g;
	uvlong n;

	g = &d->g;
	free(g->a);
	free(g->part);
	memset(g, 0, sizeof *g);
	g->nent = Gptnent;
	g->esize = Gptent;
	n = arraysect(d, g);
	if(d->nsect < 2*n + 4){
		werrstr("too small for a GPT");
		return -1;
	}
	randombytes(g->guid, 16);
	g->ents = 2;
	g->first = 2 + n;
	g->alt = d->nsect - 1;
	g->bents = g->alt - n;
	g->last = g->bents - 1;
	if((g->a = mallocz(n * d->secsize, 1)) == nil){
		werrstr("no memory");
		return -1;
	}
	d->table = Tgpt;
	return gptparts(d);
}

int
gptadd(Disk *d, uchar *type, uvlong first, uvlong last, char *name)
{
	Gpt *g;
	uchar *e;
	int i, k;

	g = &d->g;
	for(i = 0; i < (int)g->nent; i++){
		e = g->a + (usize)i*g->esize;
		if(memcmp(e, noguid, 16) != 0)
			continue;
		memset(e, 0, g->esize);
		memmove(e, type, 16);
		randombytes(e+16, 16);
		dput64(e+32, first);
		dput64(e+40, last);
		for(k = 0; name[k] != 0 && k < 36; k++)
			dput16(e+56+2*k, name[k]);
		return gptparts(d) < 0 ? -1 : i+1;
	}
	werrstr("no entry free in its GPT");
	return -1;
}

Part*
gptpart(Disk *d, char *name)
{
	char s[16];
	Part *p;

	for(p = d->g.part; p < d->g.part + d->g.npart; p++){
		snprint(s, sizeof s, "p%d", p->slot);
		if((p->name[0] != 0 && strcmp(name, p->name) == 0) || strcmp(name, s) == 0)
			return p;
	}
	werrstr("no partition %s", name);
	return nil;
}

/*
 * From each sector where a space may begin (the first usable one, and
 * after each partition) to the next partition, whole MiB of the disk.
 * Every entry counts, even one #S leaves out: it's somebody's.
 */
uvlong
gptfree(Disk *d, int i, uvlong *first)
{
	uvlong mib, at, next, end;
	Part *p;
	Gpt *g;

	g = &d->g;
	mib = (1<<20) / d->secsize;
	at = g->first;
	for(;;){
		at = (at + mib-1) / mib * mib;
		/* out of the partitions it's in, and to the start of the next */
		end = g->last + 1;
		next = at;
		for(p = g->part; p < g->part + g->npart; p++){
			if(p->first > p->last)
				continue;
			if(p->first <= at && p->last >= next)
				next = p->last < g->last ? p->last + 1 : g->last + 1;
			if(p->first > at && p->first < end)
				end = p->first;
		}
		if(next > at){
			if(next > g->last)
				return 0;
			at = next;
			continue;
		}
		if(at > g->last)
			return 0;
		next = end;
		end = end / mib * mib;
		if(end > at && i-- == 0){
			*first = at;
			return end - at;
		}
		at = next;
		if(at > g->last)
			return 0;
	}
}

void
gptmbr(Disk *d, uchar *b)
{
	uchar *e;

	memset(b, 0, d->secsize);
	e = b + 446;
	e[2] = 0x02;		/* the first sector after this one, as cylinder, head and sector */
	e[4] = Mbrgpt;
	e[5] = e[6] = e[7] = 0xFF;
	dput32(e+8, 1);
	dput32(e+12, d->nsect-1 > 0xFFFFFFFF ? 0xFFFFFFFF : d->nsect-1);
	b[510] = 0x55;
	b[511] = 0xAA;
}

void
gptheader(Disk *d, uchar *h, int backup)
{
	Gpt *g;

	g = &d->g;
	memset(h, 0, d->secsize);
	memmove(h, "EFI PART", 8);
	dput32(h+8, 0x00010000);
	dput32(h+12, Hdrmin);
	dput64(h+24, backup ? g->alt : 1);
	dput64(h+32, backup ? 1 : g->alt);
	dput64(h+40, g->first);
	dput64(h+48, g->last);
	memmove(h+56, g->guid, 16);
	dput64(h+72, backup ? g->bents : g->ents);
	dput32(h+80, g->nent);
	dput32(h+84, g->esize);
	dput32(h+88, crc32(0, g->a, (usize)g->nent*g->esize));
	dput32(h+16, crc32(0, h, Hdrmin));
}

/* each copy has a place of its own, clear of the partitions' and the other's */
static int
room(Disk *d)
{
	Gpt *g;
	uvlong n;

	g = &d->g;
	n = arraysect(d, g);
	if(g->alt != d->nsect-1){	/* nothing looks for it anywhere else, so it's no copy to rely on while the other's written */
		werrstr("the second copy of its GPT isn't at the disk's end");
		return -1;
	}
	if(g->ents >= 2 && g->ents + n <= g->first && g->bents > g->last && g->bents + n <= g->alt)
		return 0;
	werrstr("its GPT's copies aren't where they can be written");
	return -1;
}

static int
writecopy(Disk *d, int backup)
{
	Gpt *g;
	uchar *h;
	int r;

	g = &d->g;
	if((h = malloc(d->secsize)) == nil){
		werrstr("no memory");
		return -1;
	}
	gptheader(d, h, backup);
	r = -1;
	if(diskwr(d, g->a, arraysect(d, g) * d->secsize, backup ? g->bents : g->ents) == 0
	&& diskwr(d, h, d->secsize, backup ? g->alt : 1) == 0 && fsync(d->fd) == 0)
		r = 0;
	free(h);
	return r;
}

/*
 * The copy that isn't the one being believed first, and on the disk before
 * the other is begun: stopped at any point, one of the two is whole, the
 * old table or the new.
 */
int
gptwrite(Disk *d)
{
	int first;

	if(room(d) < 0)
		return -1;
	first = d->g.primary == Gok;	/* the backup */
	if(writecopy(d, first) < 0 || writecopy(d, !first) < 0)
		return -1;
	d->g.primary = Gok;
	d->g.backup = Gok;
	return 0;
}
