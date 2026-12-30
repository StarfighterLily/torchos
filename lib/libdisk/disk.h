/*
 * disk.h: the disks of #S and the partition tables on them, for the
 * programs that write one (disk(2); docs/storage.md, "The storage
 * device"): disk/part and inst. What the kernel makes of a table is
 * kernel/port/sdpart.c's, and the names here are the ones it gives.
 *
 * A disk is one of #S's by its name (sdC0), or a file holding an image of
 * one, whose name has a / in it. Each function that returns an int gives
 * -1 with the error string saying why.
 */

enum {
	Gptent	= 128,		/* an entry's bytes, and how many a new table has */
	Gptnent	= 128,
	Npartfile = 16,		/* #S has files for this many of a disk's partitions */
	Partname = 28,		/* and names them in fewer bytes than this */

	/* a Disk's table */
	Tnone	= 0,		/* sector 0 has no boot signature */
	Tboot,			/* it has, and isn't an MBR: a file system on the whole disk */
	Tmbr,
	Tgpt,
	Tbad,			/* a protective MBR, and neither GPT is whole */

	/* one of a GPT's two copies */
	Gok	= 0,
	Gbad,			/* damaged, not to be read, or not the other's twin */
	Gaway,			/* the backup, not in the disk's last sector, where it's looked for */
};

typedef struct Part Part;
typedef struct Gpt Gpt;
typedef struct Disk Disk;

struct Part {
	int	slot;		/* its entry, from 1 */
	uchar	type[16];	/* as stored */
	uvlong	first, last;	/* sectors, last included */
	char	label[36*3 + 1];	/* its name in the table */
	char	name[32];	/* the file #S makes of it: "" if it makes none */
};

struct Gpt {
	uchar	guid[16];	/* the disk's */
	uvlong	first, last;	/* the sectors partitions may have */
	uvlong	ents;		/* where the primary's entries are: its header is in sector 1 */
	uvlong	alt, bents;	/* where the backup's header is, and its entries */
	u32	nent, esize;
	uchar	*a;		/* the entries */
	int	primary, backup;	/* how each copy is */
	Part	*part;		/* those used, in the order of their entries */
	int	npart;
};

struct Disk {
	char	*name;		/* sdC0, or the file's */
	char	*data;		/* /dev/sdC0/data, or the file's */
	char	*ctl;		/* /dev/sdC0/ctl, or nil */
	char	model[64];
	uvlong	nsect;
	int	secsize;
	int	fd;		/* data, to read; to write too after diskwrite */
	int	table;
	uchar	*mbr;		/* sector 0 */
	Gpt	g;		/* if table is Tgpt */
};

int	diskopen(Disk*, char*);
int	diskwrite(Disk*);			/* opened again to write */
int	diskctl(Disk*, char*);			/* a message to its ctl: nothing for an image */
void	diskclose(Disk*);
int	diskrd(Disk*, void*, long, uvlong);	/* whole sectors, from this one on */
int	diskwr(Disk*, void*, long, uvlong);

int	gptread(Disk*);				/* table, and g, from the disk: diskopen has */
int	gptnew(Disk*);				/* an empty table in g, not yet on the disk */
int	gptparts(Disk*);			/* part, again from the entries */
int	gptadd(Disk*, uchar*, uvlong, uvlong, char*);	/* an entry, and its number */
Part*	gptpart(Disk*, char*);			/* the one whose file has this name, or pN, entry N's */
uvlong	gptfree(Disk*, int, uvlong*);		/* the i'th space free, in whole MiB: how big, and where; 0 if no more */
void	gptheader(Disk*, uchar*, int);		/* a sector of header: the backup's, or the primary's */
int	gptwrite(Disk*);			/* both copies: a machine stopped at any point leaves one whole */
void	gptmbr(Disk*, uchar*);			/* a protective MBR */

int	partnameok(char*);			/* #S would give a partition this name */
char*	parttype(uchar*, char*, int);		/* esp, or the GUID */
int	strtotype(char*, uchar*);		/* the other way */
void	randombytes(uchar*, int);
char*	diskspace(char*, int, uvlong);		/* bytes, for a person: 40 MB */
u32	dget32(uchar*);
uvlong	dget64(uchar*);
void	dput16(uchar*, u32);
void	dput32(uchar*, u32);
void	dput64(uchar*, uvlong);

extern uchar espguid[16], hearthguid[16], ashguid[16], linuxguid[16];
