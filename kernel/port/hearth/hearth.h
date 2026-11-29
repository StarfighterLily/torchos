/*
 * hearth.h: Hearth, the disk file system (docs/storage.md, "Hearth"),
 * shared by the kernel and the host tools. Each side gives it
 * hearthsys.h first: the types, mem* and str*, malloc and free, the
 * kernel's errors (error, waserror, poperror, nexterror), nsec, print,
 * and the block cache's Bdev, Buf, bread, bget, bahead, brelse, bdwrite,
 * bsync.
 *
 * Every function here may call error(). None takes a lock: the caller
 * holds the file system's across each call (#H's, or the host's one
 * thread). A Buf is never held across a call into another file system
 * function that might read the same block.
 */

enum {
	Hbsize		= 4096,
	Hcontents	= 4080,		/* a metadata block's contents, before its trailer */
	Hinosize	= 256,
	Hinoperblk	= Hbsize/Hinosize,
	Hinline		= 160,		/* bytes of data, or Hnext extents, in an inode */
	Hnext		= 20,
	Hextper		= 509,		/* extents in an extent block */
	Hextmax		= 65535,	/* blocks in one extent */
	Hahead		= 16,		/* blocks read ahead of a file read in order */
	Hnidx		= 8,		/* directories indexed at once */
	Hidxmax		= 1<<18,	/* and the most places in their tables, together: 2 MB */
	Hbitsper	= Hcontents*8,	/* bitmap bits a block */
	Hnamesz		= 32,		/* a name-table record */
	Hnameper	= Hcontents/Hnamesz,
	Hmaxname	= 255,		/* bytes in a directory entry's name */
	Hdirhdr		= 12,		/* a directory record before its name */
	Hminblocks	= 512,		/* the smallest file system, 2 MB */
	Hjmin		= 64,		/* the journal's length, in blocks */
	Hjmax		= 8192,
	Hjhdr		= 32,		/* a journal descriptor or commit block before its list */
	Hjper		= (Hcontents-Hjhdr)/8,	/* home block numbers a descriptor lists: 506 */
	Hversion	= 1,

	/* the special files (inodes below Ifirst) */
	Iinotab		= 1,
	Iroot,
	Ibmap,
	Iimap,
	Inames,
	Ilost,
	Ifirst		= 16,

	/* what kind of metadata block a trailer says */
	Ksuper		= 1,
	Kdir,
	Kbitmap,
	Knames,
	Kext,
	Kjdesc,
	Kjcommit,
	Kinode		= 100,		/* not in a trailer: an inode table block */
	Kdata,				/* nor this: an ordinary file's block */

	/* an inode's flags */
	Fused		= 1,
	Finline		= 2,
	Forphan		= 4,		/* removed and still open: in the superblock's list */

	/* the superblock's */
	Sclean		= 1,

	/* a directory record's type */
	Tfile		= 1,
	Tdir		= 2,
};

#define Efull		"file system full"
#define Enotempty	"directory not empty"
#define Ebadname	"bad character in file name"
#define Ebroken		"hearth: file system damaged; remount it"
#define Enotfs		"not a hearth file system"

typedef struct Hsuper Hsuper;
typedef struct Hdinode Hdinode;
typedef struct Hext Hext;
typedef struct Hinode Hinode;
typedef struct Hdirent Hdirent;
typedef struct Hfs Hfs;
typedef struct Hset Hset;
typedef struct Hrun Hrun;
typedef struct Hidx Hidx;

/* An inode as it is on the disk, unpacked. */
struct Hdinode {
	u64	ino;
	u32	mode;
	u32	flags;
	u32	vers;
	u32	uid;
	u32	muid;
	u32	gen;
	u64	length;
	u64	parent;
	u64	atime, mtime, ctime, btime;
	u64	extblk;
	uchar	map[Hinline];
	u32	onext;		/* with Forphan: the next in the list */
};

struct Hsuper {
	u32	version;
	u32	bsize;
	u64	nblock;
	uchar	uuid[16];
	char	name[32];
	u64	jstart, jlen;
	u64	jreplay, jseq;
	u64	nfree;
	u64	ninode;
	u32	flags;
	u64	made, mounted, checked;
	u64	orphan;		/* the first inode of a file removed and still open, or 0 */
	Hdinode	inotab;
};

struct Hext {
	u64	start;
	u32	len;
};

/*
 * An inode in memory, while someone uses it. ext holds every extent
 * (loaded when first needed); xblk the extent blocks they spill into,
 * in order. extdirty is the first extent changed since they were
 * written, or -1.
 */
struct Hinode {
	Hdinode	d;
	u32	ref;
	int	removed;	/* freed when the last reference goes */
	int	extloaded;
	Hext	*ext;
	int	next, maxext;
	u64	*xblk;
	int	nxblk, maxxblk;
	int	extdirty;
	int	xhint;		/* the extent hbmap last found a block in */
	u64	xat;		/* and the file's block it begins at */
	u64	ranext;		/* the block after the last one read */
	u64	raend;		/* as far as has been read ahead */
	u64	nblk;		/* the file's blocks: the extents' total */
	u32	nopen;		/* #H's: Chans that have it open (DMEXCL) */
	Hinode	*link;		/* Hfs.inodes */
};

struct Hdirent {
	u64	at;		/* from hdirnext: where in the directory it is */
	u64	ino;
	int	type;
	int	namelen;
	char	name[Hmaxname+1];
};

/* A set of block numbers (never 0), for the journal. */
struct Hset {
	u64	*v;		/* open addressing; 0 is empty */
	u32	n, cap;		/* cap a power of two, at least twice what it may hold */
};

/* Blocks freed, not to be had again yet. */
struct Hrun {
	u64	start;
	u64	len;
};

/*
 * A directory of more than a block, as dir.c finds names in it: the hash
 * of each entry's name and where the entry is, and the room in each
 * block. Only in memory, and only while vers is the directory's.
 */
struct Hidx {
	u64	ino;		/* 0: nothing here */
	u32	gen, vers;
	struct Hidxent {
		u32	hash;
		u32	at;	/* the entry's offset in the directory / 4, plus 1; 0 free, ~0 was used */
	} *v;			/* open addressing */
	u32	cap, used;	/* a power of two; how many of v aren't free */
	u16	*room;		/* the largest record each block has room for */
	u64	nblk, maxblk;
	u64	clock;		/* when it was last used */
};

struct Hfs {
	Bdev	*dev;
	Hsuper	sb;
	Hinode	inotab;		/* inode 1, kept in the superblock */
	Hinode	*inodes;	/* the others in use */
	Hinode	*bmapf, *imapf, *namesf;	/* held while it's mounted */
	u64	dstart;		/* the first block past the journal */
	int	rdonly;
	int	unclean;	/* it wasn't unmounted cleanly before this mount */
	int	torn;		/* block 1 was bad, and the superblock's copy used */
	int	broken;		/* a change failed half done: no more changes */
	int	sbdirty;
	int	ntx;		/* operations under way (htxbegin) */
	u64	bgoal;		/* where the next block is looked for */
	Hidx	idx[Hnidx];
	u64	idxclock, nidxmade;

	/* the journal (journal.c) */
	u64	jhead;		/* where the next transaction goes, from jstart */
	u64	jused;		/* journal blocks written since the last checkpoint */
	u64	seq;		/* the next transaction's sequence number */
	u64	*txv;		/* the running transaction's blocks, in order, pinned in the cache */
	Hset	tx;		/* and as a set */
	Hset	logged;		/* blocks in the journal since the last checkpoint */
	Hrun	*freed;		/* freed in the running transaction: not to be had before it commits */
	Hrun	*held;		/* freed, and in the journal: not before a checkpoint */
	int	nfreed, maxfreed, nheld, maxheld;
	u64	nexcl;		/* free blocks in freed and held */
	u64	txmax;		/* htxend commits a transaction this big: a quarter of the journal */
	u64	ncommit, ncheckpoint, nreplayed;
};

/* fmt.c: the format */
u32	crc32c(u32 crc, void *p, usize n);
u16	hg16(uchar*);
u32	hg32(uchar*);
u64	hg64(uchar*);
void	hp16(uchar*, u16);
void	hp32(uchar*, u32);
void	hp64(uchar*, u64);
void	hseal(uchar *blk, u64 no, int kind);
int	hsealed(uchar *blk, u64 no, int kind);	/* 1 if the trailer is right */
int	hsuperis(uchar *blk, uchar uuid[16]);	/* it begins as one does, whatever comes after: its UUID */
void	hsuperpack(uchar *blk, Hsuper*);
int	hsuperunpack(Hsuper*, uchar *blk);	/* 0, or -1 if it isn't one */
void	hinodepack(uchar *p, Hdinode*);
int	hinodeunpack(Hdinode*, uchar *p, u64 ino);	/* 0, or -1 if its number or CRC is wrong */
int	hinodevalid(Hdinode*);	/* 0, or -1 if an inode in use has fields the code can't trust */
void	hextunpack(Hext*, uchar *p);
void	hextpack(uchar *p, Hext*);
int	hdirrec(uchar *p, int avail, Hdirent*, int *reclen);	/* 0, or -1 if the record is malformed */
int	hrecsize(int namelen);
u64	hjournallen(u64 nblock);

/* fs.c: the whole file system */
void	hformat(Bdev*, u64 nblock, char *name, uchar uuid[16]);
Hfs*	hmount(Bdev*, int rdonly);
Hfs*	hmountkeep(Bdev*);	/* to write, but files removed while open stay: hearthck -f's */
void	hsync(Hfs*);
void	hunmount(Hfs*);		/* error if an inode is still in use: then the fs is still mounted */
void	hhalt(Hfs*);		/* at the machine's end: on the disk, clean if it can be, and read-only */
void	htxbegin(Hfs*);
void	htxend(Hfs*);
void	htxerr(Hfs*);		/* htxend for one that failed: broken, unless the error came before any change */
Buf*	hmread(Hfs*, u64 no, int kind);	/* a metadata block, its trailer checked */
Buf*	hmget(Hfs*, u64 no);	/* a metadata block to be written whole, zeroed */
void	hmdirty(Hfs*, Buf*, int kind);	/* changed metadata: sealed, and pinned into the running transaction */
void	hddirty(Hfs*, Buf*);	/* changed file data */
void	hwritable(Hfs*);	/* error unless changes are allowed */
void	hsuperpin(Hfs*);	/* the superblock as it is now, into the running transaction */
void	hsuperput(Hfs*);	/* and written to its copy, then home, not journaled */
noreturn void	hbad(Hfs*, u64 no);	/* a block that isn't what it should be */
noreturn void	hfail(Hfs*);	/* a change failed part way: error, and no more changes */

/* journal.c: transactions, commit, checkpoint, replay */
void	hjopen(Hfs*);		/* at mount: replay if it must */
void	hjclose(Hfs*);
void	hjpin(Hfs*, Buf*);	/* a changed metadata block, into the running transaction */
void	hjdiscard(Hfs*);	/* the running transaction forgotten, its blocks too */
void	hcommit(Hfs*);
void	hcheckpoint(Hfs*);	/* every committed block home, and the journal empty */
void	hjfreed(Hfs*, u64 no, u64 n);	/* blocks about to be freed: not to be had again yet */
u32	hjavail(Hfs*, u64 no, u32 n, u64 *skip);	/* how many from no may be had; 0 and where to look next */
int	htxretry(Hfs*);		/* after htxerr: 1 if it committed to free blocks: try again, once */
u64	hjscan(Hfs*, int replay, u64 *end, u64 *endseq);	/* whole transactions from the replay point */

/* alloc.c: the bitmaps */
u64	hballoc(Hfs*, u64 goal, u32 want, u32 *got);
void	hbfree(Hfs*, u64 no, u32 n);
u64	hialloc(Hfs*);
void	hifree(Hfs*, u64 ino);
int	hbmapget(Hfs*, int which, u64 bit);	/* which is Ibmap or Iimap */

/* inode.c: inodes and their data */
Hinode*	higet(Hfs*, u64 ino);
Hinode*	higet1(Hfs*, u64 ino, int free);	/* free: the slot must be free, for a new inode */
Hinode*	hiopen(Hfs*, u64 ino, u32 gen);	/* as a qid names it: nil if it's not in use, or another file's now */
void	hiput(Hfs*, Hinode*);
void	hiupdate(Hfs*, Hinode*);
void	hslotwrite(Hfs*, Hdinode*, u64 ino);
void	hextroom(Hinode*);	/* room in ext for one more */
void	hxblkroom(Hinode*, int want);	/* and in xblk for want */
void	hiextload(Hfs*, Hinode*);
u64	hbmap(Hfs*, Hinode*, u64 fblk);	/* the disk block of the file's block fblk */
u64	hahead(Hfs*, Hinode*, u64 fblk, u64 n);	/* the blocks from fblk will be read: how many of n that did */
u64	hgrow(Hfs*, Hinode*, u32 n, int zero);	/* n more blocks at the end: the first's disk block */
void	hunline(Hfs*, Hinode*);	/* inline data to a block; the caller writes the inode */
long	hread(Hfs*, Hinode*, void *buf, long n, u64 off);
long	hwrite(Hfs*, Hinode*, void *buf, long n, u64 off);
void	htrunc(Hfs*, Hinode*, u64 len);
int	hdatakind(Hinode*);	/* Kdir or Kdata: what the file's blocks are */

/* dir.c: directories, names and the name table */
int	hdirnext(Hfs*, Hinode *dp, u64 *off, Hdirent*);	/* 1 and the next entry from *off, or 0 at the end */
u64	hlookup(Hfs*, Hinode *dp, char *name, int len);	/* its inode, or 0 */
void	hdirdelat(Hfs*, Hinode *dp, u64 off);	/* the entry at off, as hdirnext was given it */
void	hidxfree(Hfs*);		/* every index forgotten */
Hinode*	hcreate(Hfs*, Hinode *dp, char *name, u32 mode, u32 uid);
void	hremove(Hfs*, Hinode *dp, char *name);
void	hrename(Hfs*, Hinode *dp, char *old, char *new);
void	hdiradd(Hfs*, Hinode *dp, char *name, int len, u64 ino, int type);
void	hdirdel(Hfs*, Hinode *dp, char *name, int len);
int	hdirempty(Hfs*, Hinode *dp);
void	hcheckname(char *name, int len);
u32	hnameid(Hfs*, char *name);	/* the name's index, added if it's new */
void	hnameof(Hfs*, u32 id, char name[Hnamesz]);

/* check.c: hearthck */
int	hcheck(Bdev*, int verbose);	/* how many problems, printed */

/* lib/libhearth/fill.c and fix.c: mkhearth's and hearthck's, on the host and on Torch; not the kernel's */
void	hfill(Hfs*, char *path, int isdir, u32 mode, u64 mtime, char *owner, uchar *data, u64 len);
int	hfix(Bdev*, int verbose, int *left);	/* hearthck -f: how many problems there were, and are */
