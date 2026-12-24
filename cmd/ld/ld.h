/*
 * ld.h: the linker (docs/userland.md, "Ember and building Torch on Torch";
 * ld(1)). ELF relocatable objects and archives of them in, a static
 * Torch executable out, laid out as lib/libc/ARCH/user.ld says (abi.md,
 * "Executables"), and the same bytes as LLVM's linker (ld.lld, the
 * host's build) makes of the same inputs with that script and
 * --gc-sections (design.md D18). ld.c reads the files and resolves the
 * symbols in lld's order (an archive's member is read the moment a
 * symbol it defines is wanted); lay.c keeps what's reached from _start,
 * puts each section where Torch's layout says, merges the mergeable
 * ones and gives everything its address; out.c settles the relocations
 * (amd64.c, arm64.c) and writes the file.
 */

#include <u.h>
#include <libc.h>

typedef struct Arch Arch;
typedef struct Isec Isec;
typedef struct Obj Obj;
typedef struct Osec Osec;
typedef struct Piece Piece;
typedef struct Rela Rela;
typedef struct Shard Shard;
typedef struct Sym Sym;

enum {
	/* ELF's numbers (the System V ABI's gABI, "Sections", "Symbol Table", "Program Header") */
	ET_REL		= 1,
	ET_EXEC		= 2,
	EM_X86_64	= 62,
	EM_AARCH64	= 183,

	SHT_NULL	= 0,
	SHT_PROGBITS	= 1,
	SHT_SYMTAB	= 2,
	SHT_STRTAB	= 3,
	SHT_RELA	= 4,
	SHT_NOBITS	= 8,
	SHT_REL		= 9,
	SHT_GROUP	= 17,
	SHT_LLVM_ADDRSIG = 0x6fff4c03,

	SHF_WRITE	= 0x1,
	SHF_ALLOC	= 0x2,
	SHF_EXECINSTR	= 0x4,
	SHF_MERGE	= 0x10,
	SHF_STRINGS	= 0x20,
	SHF_TLS		= 0x400,

	SHN_UNDEF	= 0,
	SHN_LORESERVE	= 0xff00,
	SHN_ABS		= 0xfff1,
	SHN_COMMON	= 0xfff2,

	STB_LOCAL	= 0,
	STB_GLOBAL	= 1,
	STB_WEAK	= 2,

	STT_NOTYPE	= 0,
	STT_SECTION	= 3,
	STT_FILE	= 4,
	STT_TLS		= 6,

	STV_DEFAULT	= 0,

	PT_LOAD		= 1,
	PF_X		= 1,
	PF_W		= 2,
	PF_R		= 4,

	Ehdrsize	= 64,
	Phdrsize	= 56,
	Shdrsize	= 64,
	Symsize		= 24,
	Relasize	= 24,

	Nshard		= 32,	/* lld's MergeNoTailSection's */
	Pagesize	= 0x1000,	/* -z max-page-size, abi.md */
	Textbase	= 0x400000,
	Maxseg		= 4,	/* the kernel's: text, read-only data, data, its symbols */
};

/* where the kernel is linked: the top 2 GB (kernel.md, "The address spaces") */
#define Kernelbase	0xffffffff80000000ULL

/* the machine ld runs on, whose /$objtype/lib -l looks in when no object has said */
#ifdef __aarch64__
#define Objtype	"arm64"
#else
#define Objtype	"x86_64"
#endif

/* outside the enum, which it would make unsigned */
#define SHF_EXCLUDE	0x80000000U

/* a symbol's kind, as lld's are */
enum {
	Kundef,
	Kdef,
	Klazy,		/* an archive member not yet read defines it */
};

struct Sym {
	char	*name;
	int	kind;
	int	bind;		/* STB_ */
	int	type;		/* STT_ */
	int	other;		/* st_other: its visibility */
	u64	value;		/* in sec (or osec), or absolute if both are nil */
	u64	size;
	Isec	*sec;
	Osec	*osec;		/* the layout's own symbols (etext...) are in an output section */
	Obj	*file;		/* that defines it; Klazy: the member that would */
	int	local;		/* one file's own: not in the table */
	int	usedobj;	/* an object names it (lld's isUsedInRegularObj) */
	int	used;		/* a live section's relocation names it */
	int	referenced;	/* an object has a reference to it */
	int	discarded;	/* defined in a section that isn't kept */
	int	script;		/* defined by the layout */
	int	said;		/* that it's undefined */
	u32	strtab;		/* where the output's string table has its name */
};

struct Rela {
	u64	off;
	u32	type;
	u32	sym;
	vlong	addend;
};

/* a piece of a mergeable section: one string, or one constant of entsize bytes */
struct Piece {
	u32	inoff;
	u32	hash;		/* xxh3's low 32 bits, shifted right once, as lld keeps them */
	u64	full;		/* the whole hash, to look it up */
	int	live;
	u64	outoff;		/* in the merged section */
};

/* one of a merged section's 32 tables: each piece once, in the order first added */
struct Shard {
	u32	*slot;		/* hash table of indexes into ent, +1; 0 is empty */
	u32	nslot;
	struct {
		uchar	*p;
		u32	len;
		u64	full;
		u64	off;
	}	*ent;
	u32	nent;
	u32	capent;
	u64	size;
};

enum {
	Iplain,
	Imerge,		/* an input's mergeable section: its pieces go to a merged one */
	Isynth,		/* a merged section, made here */
};

struct Isec {
	char	*name;
	Obj	*obj;		/* nil for a merged section */
	int	kind;
	int	index;		/* in its object */
	u32	type;
	u64	flags;
	u64	align;
	u64	entsize;
	uchar	*data;
	u64	size;
	Rela	*rel;
	int	nrel;
	int	live;
	int	discard;	/* /DISCARD/'s */
	int	eh;		/* and an .eh_frame: its symbols stay, absolute (lay.c) */
	int	desc;		/* the layout's description it's for (lay.c) */
	Osec	*out;
	u64	off;		/* in out */
	Piece	*piece;		/* Imerge */
	int	npiece;
	Isec	*merged;
	Isec	**in;		/* Isynth: the inputs merged into it */
	int	nin;
	int	capin;
	Shard	shard[Nshard];
	u64	shardoff[Nshard];
};

struct Obj {
	char	*name;		/* for messages: file, or archive(member) */
	uchar	*data;
	usize	size;
	int	lazy;		/* an archive's member not read yet */
	int	machine;
	int	nsect;
	uchar	*shdr;
	char	*shstr;
	Isec	**sect;
	int	nsym;
	int	firstglobal;
	uchar	*symtab;
	char	*strtab;
	usize	strsize;
	Sym	**sym;		/* by index: locals its own, globals in the table */
	Obj	*next;		/* the objects read, in lld's order */
};

struct Osec {
	char	*name;
	u32	type;
	u64	flags;
	u64	entsize;
	u64	align;
	u64	addr;
	u64	off;
	u64	size;
	int	hasin;
	int	seg;		/* its segment, from 0 in the layout's order, or Snone */
	Isec	**isec;
	int	nisec;
	int	capisec;
	int	index;		/* in the section headers */
	u32	shname;
	u32	link;
	u32	info;
	Osec	*next;
};

enum {
	Snone = -1,
};

struct Arch {
	char	*name;
	int	machine;
	uchar	fill[4];	/* between sections of code: lld's trap */
	/* settle one relocation of an allocated section: buf is the section's bytes at addr */
	void	(*reloc)(Isec*, uchar*, u64);
	/* one of a debugging section's: an absolute value */
	void	(*relocabs)(Isec*, Rela*, uchar*, u64, int);
};

/* ld.c */
extern Arch	*arch;
extern Obj	*objs;
extern Sym	**symtab;
extern int	nsymtab;
extern char	*entry;
extern int	strip;
extern int	kernel;
void	fatal(char*, ...);
void	error(char*, ...);
int	nerrors(void);
void*	emalloc(usize);
void*	erealloc(void*, usize);
char*	estrdup(char*);
Sym*	lookup(char*);
Sym*	insert(char*);
u16	get16(uchar*);
u32	get32(uchar*);
u64	get64(uchar*);
void	put16(uchar*, u16);
void	put32(uchar*, u32);
void	put64(uchar*, u64);
uchar*	shdr(Obj*, int);
char*	where(Isec*, u64);

/* lay.c */
extern Osec	*osecs;
extern int	nseg;		/* the layout's segments, and each one's PF_ flags */
extern int	segflags[Maxseg];
void	lay(void);
u64	symva(Sym*, vlong);
Osec*	symosec(Sym*);
u64	secva(Isec*, u64);
void	markpieces(Isec*, u64);
Piece*	pieceat(Isec*, u64);

/* out.c */
uchar*	output(vlong*);
u64	relval(Isec*, Rela*);
int	relundef(Isec*, Rela*);
int	checkint(Isec*, Rela*, vlong, int);
int	checkuint(Isec*, Rela*, u64, int);
int	checkintuint(Isec*, Rela*, u64, int);
void	badrel(Isec*, Rela*);

/* xxh3.c */
u64	xxh3(uchar*, usize);

/* amd64.c, arm64.c */
extern Arch	amd64;
extern Arch	arm64;
