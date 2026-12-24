/*
 * as.h: the assembler (docs/userland.md, "Ember and building Torch on
 * Torch"; as(1)). GNU's syntax in, an ELF relocatable object out, the
 * same bytes as LLVM's assembler makes of the same source (design.md
 * D18). as.c reads the source a line at a time: labels, directives and
 * expressions; an instruction goes to its machine's file (amd64.c, arm64.c),
 * which turns it into bytes and the places a value is still owed. Each
 * section is a list of fragments; once everything is read they are laid
 * out again until no jump grows (lay), the values owed are settled or
 * left to the linker as relocations, and elf.c writes the object.
 */

#include <u.h>
#include <libc.h>

typedef struct Arch Arch;
typedef struct Expr Expr;
typedef struct Fix Fix;
typedef struct Frag Frag;
typedef struct Reloc Reloc;
typedef struct Sect Sect;
typedef struct Sym Sym;

enum {
	/* ELF's numbers (the System V ABI's gABI, "Sections", "Symbol Table") */
	SHT_PROGBITS	= 1,
	SHT_SYMTAB	= 2,
	SHT_STRTAB	= 3,
	SHT_RELA	= 4,
	SHT_NOTE	= 7,
	SHT_NOBITS	= 8,
	SHT_INIT_ARRAY	= 14,
	SHT_FINI_ARRAY	= 15,
	SHT_PREINIT_ARRAY = 16,

	SHF_WRITE	= 0x1,
	SHF_ALLOC	= 0x2,
	SHF_EXECINSTR	= 0x4,
	SHF_MERGE	= 0x10,
	SHF_STRINGS	= 0x20,
	SHF_INFO_LINK	= 0x40,
	SHF_TLS		= 0x400,

	STB_LOCAL	= 0,
	STB_GLOBAL	= 1,
	STB_WEAK	= 2,

	STT_NOTYPE	= 0,
	STT_OBJECT	= 1,
	STT_FUNC	= 2,
	STT_SECTION	= 3,
	STT_TLS		= 6,

	STV_DEFAULT	= 0,
	STV_HIDDEN	= 2,

	SHN_ABS		= 0xfff1,
	SHN_COMMON	= 0xfff2,
};

/* a value: add - sub + off, the symbols settled once the sections are laid out */
struct Expr {
	Sym	*add;
	Sym	*sub;
	vlong	off;
	int	spec;		/* what follows the name: Splt... */
};

enum {
	Snone,
	Splt,		/* @plt */
	Sgotpcrel,	/* @gotpcrel */
	Stpoff,		/* @tpoff */
	Sgottpoff,	/* @gottpoff */

	/* AArch64's, before the name (:lo12:sym): AAELF64, "Relocation" */
	Slo12,		/* the low 12 bits of an address */
	Sgot,		/* the page of its GOT entry */
	Sgotlo12,	/* the low 12 bits of its GOT entry's address */
	Sgottprel,	/* the page of its GOT entry for its TLS offset */
	Sgottprello12,	/* the low 12 bits of that */
	Stprelhi12,	/* its offset from the thread pointer: bits 12 to 23 */
	Stprello12,	/* the low 12 bits, checked */
	Stprello12nc,	/* the low 12 bits */
	Sabsg0,		/* a movz's or movk's 16 bits of an address */
	Sabsg0nc,
	Sabsg1,
	Sabsg1nc,
	Sabsg2,
	Sabsg2nc,
	Sabsg3,
};

struct Sym {
	char	*name;
	Sym	*hash;
	Sym	*link;		/* every symbol, in the order each was first seen */
	Sect	*sect;		/* where it's defined: nil while it isn't */
	Frag	*frag;
	vlong	off;		/* in frag */
	int	bind;		/* STB_, once .globl or .weak says so */
	int	type;		/* STT_ */
	int	vis;		/* STV_ */
	int	temp;		/* .L...: never in the symbol table */
	int	global;		/* .globl */
	Expr	size;		/* .size */
	int	hassize;
	vlong	csize;		/* .comm: its size and alignment */
	vlong	calign;
	int	common;
	int	abs;		/* NAME = number (.set, .equ): a number, not a place; set again, its uses take it as it is then */
	vlong	absval;
	int	inreloc;	/* a relocation names it */
	int	late;		/* named first by a pooled value: in LLVM's order when it's used elsewhere or the pool is put out */
	int	index;		/* in the symbol table */
	Sect	*secsym;	/* this is that section's own symbol */
};

enum {
	Fdata,		/* bytes, with the places values are owed (Fix) */
	Fzero,		/* size bytes of zero (a section of no bits) */
	Fjump,		/* a jump the machine can make short or long */
	Falign,		/* to a multiple of align: the machine's no-ops in code, else fill */
};

struct Fix {
	vlong	off;		/* in its fragment */
	int	size;		/* bytes the value is written in */
	int	kind;		/* the machine's: which field, which relocation */
	int	pcrel;		/* the value is relative to where it's written */
	vlong	pcadj;		/* from where it's written to where the machine counts from */
	Expr	e;
	int	line;		/* the source's, for a message */
};

struct Frag {
	int	kind;
	Frag	*next;
	vlong	addr;		/* in its section, as last laid out */
	vlong	size;
	uchar	*buf;		/* Fdata */
	vlong	len;
	vlong	cap;
	Fix	*fix;
	int	nfix;
	int	capfix;
	int	jop;		/* Fjump: the machine's: which jump */
	Expr	target;
	int	big;		/* it has had to be the long form */
	int	line;
	vlong	align;		/* Falign */
	int	fill;		/* the byte, or -1 for no-ops */
	int	fillsize;
	vlong	max;		/* at most this many bytes, or no alignment at all */
};

struct Reloc {
	vlong	off;
	int	type;
	Sym	*sym;		/* nil: none (index 0) */
	vlong	addend;
};

struct Sect {
	char	*name;
	Sect	*next;
	u32	type;
	u64	flags;
	u64	entsize;
	vlong	align;
	Frag	*first;
	Frag	*last;
	Sym	*sym;		/* the section's own symbol, first seen when it was first switched to */
	vlong	size;
	Reloc	*rel;
	int	nrel;
	int	caprel;
	int	index;		/* in the section headers */
	int	relindex;
	vlong	fileoff;
	vlong	reloff;
	char	*relname;
	int	map;		/* what's being written here, for the mapping symbols: Mnone... */
};

enum {
	/* AArch64's mapping symbols ($x, $d): what a section holds from here on (AAELF64, "Mapping symbols") */
	Mnone,
	Mcode,
	Mdata,
};

struct Arch {
	char	*name;
	int	machine;	/* e_machine */
	int	alignpow2;	/* .align counts in powers of two */
	int	wordsize;	/* .word */
	int	hashcomment;	/* # starts a comment (else it's an immediate's mark, and // starts one) */
	vlong	textalign;	/* .text's alignment from the start */
	vlong	codealign;	/* every section of code's, from the start: 0 if only .text has one */
	int	mapsyms;	/* $x and $d where code and data start (AArch64's) */
	void	(*ins)(char*, char*);		/* assemble one instruction: its name, its operands */
	void	(*nops)(uchar*, vlong);		/* n bytes of no-ops */
	vlong	(*jumpsize)(Frag*);		/* a jump's size in the form f->big says */
	void	(*jump)(Frag*);			/* write a jump's bytes and its Fix */
	void	(*apply)(Fix*, uchar*, vlong);	/* put a settled value in its place */
	int	(*reltype)(Fix*, Sym*);	/* the relocation for a value left owed: -1 if there's none */
	int	(*withsym)(Fix*);		/* its relocation names a local symbol, not the symbol's section and an offset */
};

enum {
	Kdata	= 0,	/* a Fix's kind for .byte...quad; the machine's own kinds follow */
};

/* as.c */
extern Arch	*arch;
extern Sect	*sects;
extern Sect	*cursect;
extern Sym	*syms;
extern int	lineno;
extern char	*filename;
noreturn void	fatal(char*, ...);
void	error(char*, ...);
void*	emalloc(usize);
void*	erealloc(void*, usize);
char*	estrdup(char*);
Sym*	lookup(char*);
Sym*	symdot(void);
Sym*	pooled(Expr*, int);
char*	poolexpr(char*, Expr*);
void	mapsym(int);
Frag*	newfrag(int);
Frag*	datafrag(void);
void	emit(uchar*, int);
void	emit1(int);
void	emitle(u64, int);
Fix*	addfix(Frag*, vlong, int, int, int, Expr*);
char*	skipsp(char*);
char*	expr(char*, Expr*);
int	isconst(Expr*, vlong*);
vlong	symaddr(Sym*);
void	lay(void);

/* amd64.c, arm64.c */
extern Arch	amd64;
extern Arch	arm64;

/* elf.c */
void	settle(void);
uchar*	elfwrite(vlong*);
