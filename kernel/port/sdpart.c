#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * A disk's partitions, for #S (docs/storage.md, "The storage device"):
 * behind a protective MBR, the GPT, from its primary header or, if that
 * or its entries are bad, the backup in the last sector; behind any other
 * MBR, its four primary partitions (extended ones aren't followed). Layouts are the UEFI
 * specification's, 2.10, section 5 ("GUID Partition Table Disk Layout"):
 * the header at LBA 1, the entry array it names, each entry a type GUID,
 * a partition GUID, the first and last LBA (inclusive), attributes, and a
 * name of 36 UTF-16LE units; CRC32 as in ISO 3309 (zlib's crc32).
 *
 * A partition is named by its GPT name where that is a plain file name,
 * short and unique on the disk; else esp if it is the EFI system
 * partition (and only it would be); else p and its entry's number,
 * counting from 1, which doesn't change when another partition does.
 */

enum {
	Gpthdrmin	= 92,		/* the header's size in revision 1.0 */
	Gptentmin	= 128,
	Gptarraymax	= 1024*1024,	/* entries beyond this many bytes are not looked at */
	Gptnamelen	= 36,		/* UTF-16 units */
	Mbrtype	= 0xEE,		/* the protective MBR's one partition, standing for a GPT */
};

/* EFI system partition: C12A7328-F81F-11D2-BA4B-00A0C93EC93B, the first three fields little-endian as stored */
static uchar espguid[16] = {
	0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B,
};

typedef struct Cand Cand;
struct Cand {
	int	slot;
	uvlong	start, end;
	int	esp;
	int	dup;		/* another would have the same name */
	char	name[KNAMELEN];	/* the GPT's name if it may be used, or "" */
};

typedef struct Table Table;
struct Table {
	Cand	c[Npart];
	int	n;
	int	dropped;	/* entries past Npart */
	int	outside;	/* entries outside the disk's usable sectors */
};

static u32 crctab[256];

static void
crcinit(void)
{
	u32 c;

	for(int i = 0; i < 256; i++){
		c = i;
		for(int k = 0; k < 8; k++)
			c = c & 1 ? 0xEDB88320 ^ c >> 1 : c >> 1;
		crctab[i] = c;
	}
}

/* crc is what a previous call gave, 0 to begin */
static u32
crc32(u32 crc, uchar *p, usize n)
{
	if(crctab[1] == 0)
		crcinit();
	crc = ~crc;
	while(n-- > 0)
		crc = crctab[(crc ^ *p++) & 0xFF] ^ crc >> 8;
	return ~crc;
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
rdsec(SDunit *u, uchar *b, uvlong sec, u32 nsec)
{
	u->bio(u, 0, b, nsec, sec);
}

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
	/* the disk's other files, whether or not it has them all */
	if(strcmp(s, "ctl") == 0 || strcmp(s, "data") == 0 || strcmp(s, "identify") == 0 || strcmp(s, "smart") == 0)
		return 0;
	/* p and digits are the names given to the others */
	if(s[0] == 'p' && s[1] != 0){
		for(p = s+1; *p >= '0' && *p <= '9'; p++)
			;
		if(*p == 0)
			return 0;
	}
	return 1;
}

/* the entry's UTF-16 name into c->name, or "" if it can't be a file's name */
static void
gptname(Cand *c, uchar *e)
{
	int i, r;

	for(i = 0; i < Gptnamelen; i++){
		r = e[2*i] | e[2*i+1] << 8;
		if(r == 0)
			break;
		if(r > 0x7F || i >= KNAMELEN-1){
			c->name[0] = 0;
			return;
		}
		c->name[i] = r;
	}
	c->name[i] = 0;
	if(!nameok(c->name))
		c->name[0] = 0;
}

static void
add(Table *t, int slot, uvlong start, uvlong end, int esp, uchar *name)
{
	Cand *c;

	if(t->n >= Npart){
		t->dropped++;
		return;
	}
	c = &t->c[t->n++];
	memset(c, 0, sizeof *c);
	c->slot = slot;
	c->start = start;
	c->end = end;
	c->esp = esp;
	if(name != nil)
		gptname(c, name);
}

/*
 * The GPT whose header is at lba, if it and its entries are whole, into t;
 * else 0. b is Sdmaxio bytes.
 */
static int
gpt(SDunit *u, uchar *b, uvlong lba, Table *t)
{
	u32 hsize, crc, nent, esize, ecrc, ss, nsec;
	uvlong first, last, ents, bytes, off, k, sec, s, l;
	uchar *e;
	int slot;

	ss = u->secsize;
	rdsec(u, b, lba, 1);
	if(memcmp(b, "EFI PART", 8) != 0)
		return 0;
	hsize = get32(b+12);
	if(hsize < Gpthdrmin || hsize > ss)
		return 0;
	crc = get32(b+16);
	memset(b+16, 0, 4);
	if(crc32(0, b, hsize) != crc || get64(b+24) != lba)
		return 0;
	first = get64(b+40);
	last = get64(b+48);
	ents = get64(b+72);
	nent = get32(b+80);
	esize = get32(b+84);
	ecrc = get32(b+88);
	/* entries are 128 bytes times a power of two (5.3.2), and the array is read in whole entries per buffer */
	if(esize < Gptentmin || esize > Sdmaxio || (esize & (esize-1)) != 0)
		return 0;
	bytes = (uvlong)nent * esize;
	if(bytes > Gptarraymax || ents >= u->sectors || (bytes + ss - 1) / ss > u->sectors - ents)
		return 0;
	if(first > last || last >= u->sectors)
		return 0;

	memset(t, 0, sizeof *t);
	crc = 0;
	for(off = 0; off < bytes; off += k){
		k = bytes - off;
		if(k > Sdmaxio)
			k = Sdmaxio;
		sec = ents + off / ss;
		nsec = (k + ss - 1) / ss;
		rdsec(u, b, sec, nsec);
		crc = crc32(crc, b, k);
		for(e = b; e < b + k; e += esize){
			slot = (off + (e - b)) / esize + 1;
			if(memcmp(e, (uchar[16]){0}, 16) == 0)
				continue;			/* unused */
			s = get64(e+32);
			l = get64(e+40);
			if(s > l || s < first || l > last){
				t->outside++;
				continue;
			}
			add(t, slot, s, l+1, memcmp(e, espguid, 16) == 0, e+56);
		}
	}
	return crc == ecrc;
}

/*
 * What sector 0, in b, is: Mbrnone, an MBR, or a protective MBR (one of
 * its entries EE, as the UEFI specification requires of a GPT disk, and
 * as a hybrid MBR has too). A GPT is believed only behind one: a disk
 * written whole with an MBR image keeps whatever backup GPT was in its
 * last sectors, CRCs and all, and that table is not the disk's.
 */
enum {
	Mbrnone,
	Mbrplain,
	Mbrprotective,
};

static int
mbrkind(uchar *b)
{
	uchar *e;
	int pmbr;

	if(b[510] != 0x55 || b[511] != 0xAA)
		return Mbrnone;
	/* a FAT volume with no partition table also ends in 55 AA: an MBR's status bytes are 00 or 80 */
	pmbr = 0;
	for(int i = 0; i < 4; i++){
		e = b + 446 + 16*i;
		if((e[0] & 0x7F) != 0)
			return Mbrnone;
		if(e[4] == Mbrtype)
			pmbr = 1;
	}
	return pmbr ? Mbrprotective : Mbrplain;
}

/* the primary partitions of the MBR in b into t */
static void
mbr(SDunit *u, uchar *b, Table *t)
{
	uchar *e;
	uvlong s, n;

	memset(t, 0, sizeof *t);
	for(int i = 0; i < 4; i++){
		e = b + 446 + 16*i;
		s = get32(e+8);
		n = get32(e+12);
		if(e[4] == 0 || n == 0)
			continue;
		if(e[4] == 0x05 || e[4] == 0x0F || e[4] == 0x85)
			continue;			/* extended: not followed */
		if(s == 0 || s > u->sectors || n > u->sectors - s){
			t->outside++;
			continue;
		}
		add(t, i+1, s, s+n, 0, nil);
	}
}

/* names: the GPT's, or esp, where no other partition would have the same; otherwise p and the slot */
static void
nameparts(Table *t)
{
	Cand *c, *d;
	int dup;

	for(c = t->c; c < t->c + t->n; c++)
		if(c->name[0] == 0 && c->esp)
			kstrcpy(c->name, "esp", sizeof c->name);
	for(c = t->c; c < t->c + t->n; c++){
		if(c->name[0] == 0)
			continue;
		dup = 0;
		for(d = t->c; d < t->c + t->n; d++)
			if(d != c && strcmp(c->name, d->name) == 0)
				dup = 1;
		c->dup = dup;
	}
	for(c = t->c; c < t->c + t->n; c++)
		if(c->name[0] == 0 || c->dup)
			snprint(c->name, sizeof c->name, "p%d", c->slot);
}

static void
readtable(SDunit *u, uchar *b, Table *t)
{
	char *what;

	memset(t, 0, sizeof *t);
	rdsec(u, b, 0, 1);
	switch(mbrkind(b)){
	case Mbrnone:
		return;
	case Mbrplain:
		mbr(u, b, t);
		what = "mbr";
		break;
	default:
		what = "gpt";
		if(u->sectors >= 3 && gpt(u, b, 1, t))
			break;
		if(u->sectors >= 3 && gpt(u, b, u->sectors - 1, t)){
			print("torch: %s: the GPT's primary header or entries are bad; using the backup\n", u->name);
			break;
		}
		print("torch: %s: a protective MBR, but no good GPT\n", u->name);
		memset(t, 0, sizeof *t);
		return;
	}
	if(t->outside > 0)
		print("torch: %s: %d partitions outside the disk, left out\n", u->name, t->outside);
	if(t->dropped > 0)
		print("torch: %s: %d partitions past the first %d, left out\n", u->name, t->dropped, Npart);
	nameparts(t);
	for(int i = 0; i < t->n; i++)
		print("torch: %s: %s %s %llu %llu\n", u->name, what, t->c[i].name, t->c[i].start, t->c[i].end);
}

/* p's version: what it was, if the old table had one with its entry and its sectors */
static u32
partvers(SDunit *u, SDpart *p)
{
	SDpart *o;

	for(o = u->part; o < u->part + u->npart; o++)
		if(o->slot == p->slot && o->start == p->start && o->end == p->end)
			return o->vers;
	return ++u->partvers;
}

/*
 * Read u's partition table into u->part, with u->lk held. A partition
 * that has the entry and the sectors it had keeps its version, whatever
 * it's called now, so a file of it that's open goes on: the root's disk
 * can have a partition added. One that's new, or moved, has a version none
 * had before, and files opened under the old table fail. If the disk can't
 * be read, the error is the caller's and the table stays as it was
 * (unread, if it was), so the next look tries again.
 */
void
sdreadparts(SDunit *u)
{
	SDpart p[Npart];
	Table *t;
	uchar *b;
	int n;

	t = malloc(sizeof *t);
	b = malloc(Sdmaxio);
	if(t == nil || b == nil){
		free(t);
		free(b);
		error(Enomem);
	}
	if(waserror()){
		free(t);
		free(b);
		nexterror();
	}
	readtable(u, b, t);
	poperror();
	memset(p, 0, sizeof p);
	n = t->n;
	for(int i = 0; i < n; i++){
		kstrcpy(p[i].name, t->c[i].name, sizeof p[i].name);
		p[i].start = t->c[i].start;
		p[i].end = t->c[i].end;
		p[i].slot = t->c[i].slot;
		p[i].vers = partvers(u, &p[i]);
	}
	free(t);
	free(b);
	memmove(u->part, p, sizeof p);
	u->npart = n;
	u->partsread = 1;
}
