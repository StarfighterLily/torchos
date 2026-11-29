/*
 * fat.h: FAT12, FAT16 and FAT32 with long names (docs/storage.md, "FAT"),
 * for fatfs and mkfat, and on the host for fattest. A Fat is a volume,
 * reached through its io; an Fnode is a file or directory of it in use,
 * counted by references. A call that fails returns -1 or nil and leaves
 * why in the error string.
 *
 * The format is Microsoft's FAT32 File System Specification, version 1.03
 * (fatgen103).
 *
 * Needs <u.h> and <libc.h> first. One process uses a Fat at a time.
 */

typedef struct Fat Fat;
typedef struct Fnode Fnode;
typedef struct Fblk Fblk;
typedef struct Fgen Fgen;
typedef struct Fent Fent;
typedef struct Ffmt Ffmt;

enum {
	Fnset		= 64,		/* the cache of the FAT's and directories' sectors */
	Fnway		= 4,
	Fnhash		= 64,
	Fnamemax	= 255,		/* bytes of UTF-8 in a name */
	Fdirmax		= 65536,	/* entries in a directory */
	Fentsz		= 32,		/* bytes in one */

	/* a directory entry's attributes */
	Ardonly		= 0x01,
	Ahidden		= 0x02,
	Asystem		= 0x04,
	Avolume		= 0x08,
	Adir		= 0x10,
	Aarchive	= 0x20,
	Along		= 0x0F,		/* all of the first four: a piece of a long name */
	Alongmask	= 0x3F,
};

/* what a cluster's entry in the FAT says, besides the next cluster */
#define Cfree	0U
#define Cbad	0xFFFFFFFEU
#define Ceoc	0xFFFFFFFFU

struct Fblk {
	int	valid;
	int	dirty;
	int	isfat;		/* a sector of the FAT in use: written to its copies too */
	u32	sec;
	u32	used;		/* the cache's clock when it last was */
	uchar	*data;
};

/* a place in a directory, whose file has changed or gone since the server started */
struct Fgen {
	u64	loc;
	u32	gen;		/* files gone from there */
	u32	vers;		/* of the one there now */
	Fgen	*next;
};

struct Fnode {
	Fnode	*parent;	/* itself, for the root */
	Fnode	*next;		/* in the hash of loc */
	int	ref;		/* the users', and a child's on its parent */
	int	isroot;
	int	isdir;
	int	gone;		/* removed: its clusters go with the last reference */
	int	dirty;		/* what's here isn't in its directory entry yet */
	u64	loc;		/* its short entry's place on the volume, in entries; 0 for the root */
	u64	path;		/* qid */
	u32	vers;
	u32	idx;		/* its short entry's index in the parent */
	int	nlong;		/* pieces of long name just before that */
	u8	attr;
	u32	clus;		/* the first cluster, 0 if none (or a fixed root) */
	u32	size;		/* a directory's is 0 */
	u32	mtime;
	u32	atime;
	char	name[Fnamemax+1];

	u32	from;		/* the end of its chain in the FAT, if to isn't 0: what's after it is to, when it's there */
	u32	to;
	u32	ci;		/* the last cluster looked up: the ci'th is cc (0 if not set) */
	u32	cc;
};

/* a directory entry, as read */
struct Fent {
	u32	idx;
	int	nlong;
	u64	loc;
	u8	attr;
	u32	clus;
	u32	size;
	u32	mtime;
	u32	atime;
	char	name[Fnamemax+1];	/* the one to show */
	char	shortname[8*3+1+3*3+1];	/* the 8.3 one, in UTF-8 */
};

struct Fat {
	/* the user's, set before fatopen or fatformat */
	int	(*io)(Fat*, int write, void *buf, long n, vlong off);	/* all n bytes, 0 or -1 */
	u32	(*now)(void);
	int	(*flush)(Fat*);	/* what's been written on the disk itself, 0 or -1; nil if it always is */
	void	*aux;
	vlong	length;		/* of the file or partition, 0 if not known */
	int	rdonly;		/* change nothing */

	int	unflushed;	/* written since the last flush */
	int	bad;		/* damaged, or a write failed: change nothing more */
	int	wasdirty;	/* not clean when it was opened, so left so */
	int	marked;		/* not clean on the disk now */
	int	ngone;		/* files removed and still in use */

	int	type;		/* 12, 16 or 32 */
	u32	secsize;
	u32	clussec;
	u32	cluslen;	/* bytes */
	u32	fatsec;		/* the first FAT's first sector */
	u32	fatlen;		/* sectors in one */
	u32	nfat;
	u32	curfat;		/* the one read */
	int	mirror;		/* and all of them written */
	u32	rootsec;	/* FAT12, FAT16: the root's sectors */
	u32	rootent;	/* and its entries */
	u32	rootclus;	/* FAT32: its first cluster */
	u32	datasec;	/* cluster 2 */
	u32	nclus;		/* clusters are 2..nclus+1 */
	u32	infosec;	/* FAT32's FSInfo, 0 if none */
	int	infochanged;
	u32	nfree;		/* free clusters, ~0 if not known */
	u32	hint;		/* where to look for one */

	Fblk	blk[Fnset][Fnway];
	u32	clock;
	uchar	*zero;		/* a cluster of zeros */
	Fnode	*hash[Fnhash];
	Fgen	*gen[Fnhash];
	Fnode	*root;
};

/* fatformat's choices; 0 is its own choice */
struct Ffmt {
	int	type;
	u32	clussec;
	u32	hidden;		/* sectors before the volume on its disk */
	u32	serial;
	u32	nfree;		/* free clusters (fatformat's answer, as are type and clussec) */
	char	label[12];
};

/* vol.c */
int	fatopen(Fat*);
void	fatclose(Fat*);			/* fatsync, and everything freed: every node put first */
int	fatsync(Fat*);			/* what's waiting to be written */
Fnode*	fatref(Fnode*);
void	fatput(Fat*, Fnode*);		/* a reference given up */
long	fatread(Fat*, Fnode*, void*, long, vlong);
long	fatwrite(Fat*, Fnode*, void*, long, vlong);
int	fatresize(Fat*, Fnode*, vlong);
int	fatsettime(Fat*, Fnode*, u32 mtime);
int	fatsetrdonly(Fat*, Fnode*, int);

/* name.c */
Fnode*	fatwalk(Fat*, Fnode *dir, char *name);	/* a new reference */
Fnode*	fatcreate(Fat*, Fnode *dir, char *name, int isdir, int rdonly);
int	fatremove(Fat*, Fnode*);
int	fatrename(Fat*, Fnode*, char *name);
int	fatdirread(Fat*, Fnode *dir, u32 *idx, Fent*, u64 *path, u32 *vers);	/* the next entry from *idx: 1, 0 at the end, -1 */

/* format.c */
int	fatformat(Fat*, vlong size, Ffmt*);

/* between the files */
int	fatcorrupt(Fat*, char*);	/* -1 */
int	fatbegin(Fat*);			/* before a change: 0 if it may be made */
Fblk*	fatblk(Fat*, u32 sec, int isfat);	/* good until two more */
int	fatwriteblks(Fat*, int isfat);	/* the dirty ones of that kind */
int	fatlink(Fat*);			/* chains' new parts put in the FAT, then joined to the old */
int	fatput1(Fat*, Fnode*);		/* a dirty node's directory entry, into the cache: after fatlink */
int	fatgrowdir(Fat*, Fnode*);	/* a cluster more, zeros */
u32	fatalloc(Fat*, u32 after);	/* a cluster, the end of a chain of its own; 0 if none */
int	fatfreechain(Fat*, u32 clus, int isdir);
int	fatzeroclus(Fat*, u32 clus);
u32	fatclussec(Fat*, u32 clus);
int	fatclus(Fat*, Fnode*, u32 i, u32 *clus);	/* the i'th: 1, 0 past the end, -1 */
Fgen*	fatgen(Fat*, u64 loc, int make);
u32	fatgettime(uint date, uint time);
void	fatputtime(uchar *date, uchar *time, u32 t);
int	fatchecknode(Fat*);		/* 0 if no node but the root is in use */

#define GET16(p)	((p)[0] | (p)[1]<<8)
#define GET32(p)	((p)[0] | (p)[1]<<8 | (p)[2]<<16 | (u32)(p)[3]<<24)
#define PUT16(p, v)	((p)[0] = (v)&0xFF, (p)[1] = (v)>>8&0xFF)
#define PUT32(p, v)	((p)[0] = (v)&0xFF, (p)[1] = (v)>>8&0xFF, (p)[2] = (v)>>16&0xFF, (p)[3] = (v)>>24&0xFF)
