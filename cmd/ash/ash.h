/*
 * ash.h: Ash, the archive of daily snapshots (docs/storage.md, "Ash").
 * An arena of blocks addressed by their hash (arena.c), an index of
 * where each is (index.c), streams of blocks under trees of pointer
 * blocks (stream.c), directories and roots (dir.c), and what's done with
 * them: snap.c stores a tree, serve.c shows the snapshots as files,
 * prune.c copies those still wanted into a new arena; remote.c is an
 * arena on another machine, and that machine's end.
 *
 * Functions that can fail return -1 (or nil) with the error string set.
 */

enum {
	Hashsize	= 32,		/* BLAKE2b-256 */
	Blocksize	= 65536,	/* a block's data, at most */
	Fanout		= Blocksize / Hashsize,	/* hashes in a pointer block */
	Maxdepth	= 5,		/* levels of pointer blocks: 64 KB × 2048^5 is past any length */
	Arenahdr	= 512,
	Bhdr		= 52,		/* a block's header in the arena */
	Indexhdr	= 64,
	Slotsize	= 40,
	Minslots	= 1024,
	Ncache		= 32,		/* blocks read, kept */
	Maxpath		= 1024,
	Statmax		= 4096,		/* a stat record, the longest */
	Maxdir		= 16*1024*1024,	/* the most a directory's entries may take */
	Idlen		= 16,

	/* a block's type, and its compression */
	Tdata		= 1,
	Tpointer,
	Tdir,
	Troot,
	Cnone		= 0,
	Cdeflate,
};

typedef struct Arena Arena;
typedef struct Cblock Cblock;
typedef struct Ent Ent;
typedef struct Root Root;
typedef struct Swriter Swriter;

struct Cblock {
	uchar	hash[Hashsize];
	int	type;
	int	n;		/* -1: empty */
	uchar	*data;
	uvlong	used;
};

struct Arena {
	char	*file;
	char	*ifile;
	int	fd;
	int	ifd;
	int	lockfd;		/* -1 for a reader */
	int	rfd;		/* another machine's (remote.c); -1 */
	uchar	*rhash;		/* its roots' hashes: roots[i] is i */
	char	*source;	/* what it calls this machine */
	int	dev;		/* a partition, not a file */
	uchar	id[Idlen];
	uvlong	size;		/* the most it may hold; 0, no limit */
	uvlong	end;		/* where the next block goes */
	uvlong	nslot;
	uvlong	nused;
	uvlong	*roots;		/* where each root block is */
	int	nroot;
	Qid	iqid;		/* the index's, when read */

	uvlong	nwrite;		/* blocks written since opened */
	Cblock	cache[Ncache];
	uvlong	tick;
};

/* an entry of a directory: what stat said, and the hash of its contents */
struct Ent {
	Dir	d;		/* d.length is the stream's length, a directory's too */
	uchar	hash[Hashsize];
};

struct Root {
	char	*name;		/* 2026/1116 */
	char	*source;
	char	*tree;
	long	time;
	uvlong	files;
	uvlong	read;
	uchar	hash[Hashsize];	/* its own */
	uchar	prev[Hashsize];
	int	hasprev;
	Ent	top;
	char	*buf;		/* what top's strings point into */
};

/* a stream being written: its blocks stored as they fill */
struct Swriter {
	Arena	*a;
	int	type;		/* of its leaves: Tdata or Tdir */
	uchar	*buf;
	int	n;
	uvlong	length;
	int	nleaf;
	uchar	*lev[Maxdepth+2];	/* hashes of the level below, not yet in a pointer block */
	int	nlev[Maxdepth+2];
};

/* arena.c */
int	arenaformat(char *file, char *ifile, uvlong size);
Arena*	arenaopen(char *file, char *ifile, int write);
void	arenaclose(Arena*);
int	arenawrite(Arena*, int type, uchar *data, int n, uchar *hash);	/* stored, or found stored */
int	arenaread(Arena*, uchar *hash, int type, uchar *buf, int max);	/* its length */
int	arenacopy(Arena *from, uchar *hash, int type, Arena *to);	/* as stored, unless it's there */
int	arenareadat(Arena*, uvlong off, int *type, uchar *hash, uchar *buf);
int	arenaroot(Arena*, uvlong off);	/* add a root at off: the index says so once synced */
int	arenaaddroot(Arena*, uchar *hash);	/* the root block with this hash a snapshot, synced */
int	arenasync(Arena*);
int	arenarefresh(Arena*);	/* a reader: the index read again if it changed; 1 if it had */
vlong	arenascan(Arena*, uvlong from, int (*f)(Arena*, uvlong off, int type, uchar *hash, uchar *data, int n, void*), void*);
vlong	arenablock(Arena*, uchar *hash);	/* where a block is, -1 if not stored */
int	blockat(Arena*, uvlong off, uchar *hash);	/* is that block there? */
void	blockhash(int type, uchar *data, int n, uchar *hash);
uvlong	g64(uchar*);
u32	g32(uchar*);
void	p64(uchar*, uvlong);
void	p32(uchar*, u32);

/* index.c */
int	indexload(Arena*);
int	indexcreate(Arena*, char *file, uvlong nslot);
vlong	indexfind(Arena*, uchar *hash);	/* where the index says it is, checked; -1 */
int	indexadd(Arena*, uchar *hash, uvlong off);
int	indexwriteroots(Arena*);
int	indexwritehdr(Arena*);
int	indexrebuild(Arena*);
int	indexcatchup(Arena*);

/* stream.c */
int	depth(uvlong length);
Swriter*	swopen(Arena*, int type);
int	swrite(Swriter*, uchar*, long);
int	swclose(Swriter*, uchar *hash);	/* the stream's hash; frees it */
void	swfree(Swriter*);
long	sread(Arena*, int type, uchar *hash, uvlong length, uchar *buf, long n, uvlong off);
uchar*	sreadall(Arena*, int type, uchar *hash, uvlong length);	/* malloc'd */

/* dir.c */
int	entpack(Ent*, uchar *buf, int max);	/* its size; 0 if it doesn't fit */
int	entunpack(uchar *buf, int n, Ent*, char *strs);	/* the bytes it took, 0 if bad */
Ent*	dirload(Arena*, Ent *dir, int *nent, char **strs);	/* a directory's entries: malloc'd, strs too */
Root*	rootload(Arena*, uvlong off);
void	rootfree(Root*);
char*	hashfmt(uchar*);	/* hex, static */

/* snap.c */
int	snap(Arena*, char *tree, char *name, int verbose);

/* prune.c */
int	prune(Arena*, char *keep, int dryrun, int verbose, int stop);
int	pruneresume(char *file);
int	pruneresumedev(Arena*);
int	pruneadopt(Arena*);

/* remote.c */
Arena*	arenadial(char *keys, char *machine, char *addr);
int	rwrite(Arena*, int type, uchar *data, int n, uchar *hash);
int	rread(Arena*, uchar *hash, int type, uchar *buf, int max);
int	rroot(Arena*, uchar *hash);
void	store(char *file, char *ifile);

/* serve.c */
void	serve(Arena*, char *source, char *mtpt);

char*	sysname(void);
