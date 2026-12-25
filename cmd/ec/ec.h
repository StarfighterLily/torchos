/*
 * ec.h: Ember's compiler (docs/ember.md, D19). The front end reads what
 * cpp made of a file, parses it into declarations and statements, and
 * writes QBE's intermediate language as it goes: an expression is a tree
 * (Node), typed and folded as it's built, then written by gen.c.
 */

typedef struct Pos Pos;
typedef struct Tok Tok;
typedef struct Type Type;
typedef struct Field Field;
typedef struct Param Param;
typedef struct Sym Sym;
typedef struct Node Node;
typedef struct Buf Buf;
typedef struct Init Init;
typedef struct Reloc Reloc;

struct Pos {
	char	*file;
	int	line;
};

/* tokens: the punctuators by name, then the keywords */
enum {
	Teof,
	Tname,
	Tnum,
	Tstr,
	Tlparen, Trparen, Tlbrack, Trbrack, Tlbrace, Trbrace,
	Tsemi, Tcomma, Tcolon, Tquest, Tdot, Tarrow, Tellipsis,
	Tplus, Tminus, Tstar, Tslash, Tpercent, Tamp, Tbar, Tcaret, Ttilde, Tnot,
	Tshl, Tshr, Tlt, Tgt, Tle, Tge, Teq, Tne, Tandand, Toror,
	Tinc, Tdec,
	Tassign, Taddeq, Tsubeq, Tmuleq, Tdiveq, Tmodeq, Tandeq, Toreq, Txoreq, Tshleq, Tshreq,
	/* keywords */
	Kfirst,
	Kint = Kfirst, Kuint, Kshort, Kushort, Kbyte, Ksbyte, Kchar, Klong, Kulong, Kvoid,
	Ksigned, Kunsigned,
	Kstruct, Kunion, Kenum, Ktypedef, Kextern, Kstatic, Kconst, Knaked, Knoreturn,
	Kif, Kelse, Kwhile, Kdo, Kfor, Kswitch, Kcase, Kdefault, Kbreak, Kcontinue, Kreturn, Kgoto,
	Ksizeof, Kasm, Kstaticassert, Kattribute, Kvalist, Knotember,
	Klast,
};

struct Tok {
	int	kind;
	char	*s;		/* a name's, a string's bytes */
	int	len;		/* a string's length, without the 0 */
	uvlong	v;		/* a number's value */
	Type	*type;		/* a number's type */
	Pos	pos;
};

/* types */
enum {
	Tyvoid,
	Tybyte, Tysbyte, Tyshort, Tyushort, Tyint, Tyuint, Tylong, Tyulong,
	Typtr, Tyarray, Tyfunc, Tystruct, Tyunion,
};

struct Field {
	char	*name;
	Type	*type;
	vlong	off;
	int	bitfield;	/* off is then its unit's, of type's size */
	int	bits;		/* a bit-field's width */
	int	bitoff;		/* from bit 0 of the unit at off */
	Field	*next;
};

struct Param {
	char	*name;
	Type	*type;
	Pos	pos;
	Param	*next;
};

struct Type {
	int	kind;
	vlong	size;
	int	align;
	Type	*base;		/* a pointer's, an array's element, a function's result */
	vlong	n;		/* an array's length; -1 if not yet known */
	Field	*fields;	/* a struct's or union's */
	int	complete;
	char	*tag;
	Param	*params;	/* a function's */
	int	variadic;
	int	noproto;	/* declared () */
	char	*qname;		/* a struct's QBE type, once written */
	int	id;
};

/* symbols */
enum {
	Svar,
	Sfunc,
	Stypedef,
	Sconst,		/* an enum's member or a const scalar: value */
	Sbuiltin,	/* min, max, abs */
};

enum {
	Snone,
	Sextern,
	Sstatic,
	Sauto,
	Sparam,
};

struct Sym {
	char	*name;
	int	kind;
	int	storage;
	Type	*type;
	vlong	value;
	char	*asmname;	/* a global's or static's symbol */
	char	*addr;		/* a local's: the temporary holding its slot's address */
	char	*strbytes;	/* a string literal's */
	int	defined;
	int	isnaked;
	int	tentative;	/* a global with no initializer yet: zeros, at the end */
	Sym	*nextglobal;
	int	level;
	Pos	pos;
	Sym	*next;		/* in the hash chain */
};

/* expression nodes */
enum {
	Onum,
	Ostr,
	Ovar,
	Ocall,
	Oderef,
	Oaddr,
	Ofield,		/* a bit-field: l the address of its unit */
	Oneg, Ocom, Onot,
	Oadd, Osub, Omul, Odiv, Omod, Oshl, Oshr, Oand, Oor, Oxor,
	Oeq, One, Olt, Ole, Ogt, Oge,
	Oandand, Ooror,
	Ocond,
	Oassign,
	Oasgop,		/* l op= r: op in sub */
	Opreinc, Opostinc,	/* by v: 1, -1, or an element's size */
	Ocomma,
	Ocast,
	Ovastart, Ovaarg, Ovaend,
	Obuiltin,	/* min, max, abs: which in sub */
};

struct Node {
	int	op;
	int	sub;
	Type	*type;
	Pos	pos;
	Node	*l;
	Node	*r;
	Node	*x;		/* ?:'s third */
	Node	**args;
	int	nargs;
	uvlong	v;		/* Onum's value; Ostr's number */
	Sym	*sym;
	Field	*field;
	Type	*ftype;		/* a call's function's */
	Type	*ot;		/* the type an operation is done in: a comparison's, an op='s */
};

/* a piece of an initializer: n, of type type, at off in the object */
struct Init {
	vlong	off;
	Type	*type;
	Field	*field;	/* a bit-field's, at its unit's off */
	Node	*n;
	Init	*next;
};

/* a static's address in data */
struct Reloc {
	vlong	off;
	char	*sym;
	vlong	add;
	Reloc	*next;
};

/* a growing piece of text */
struct Buf {
	char	*s;
	usize	n;
	usize	cap;
};

enum {
	Mamd64,
	Marm64,
	Maxerrors = 10,
};

/* lex.c */
extern Tok tok;
void	lexinit(char*, char*, usize);
void	next(void);
Tok	peek(void);
int	got(int);
void	expect(int, char*);
char*	tokname(int);

/* main.c */
extern int machine;
extern int nerrors;
void	error(Pos, char*, ...);
void	syntax(Pos, char*, ...);
void*	emalloc(usize);
char*	estrdup(char*);
int	compile(char*, char*, char*, char*);

/* type.c */
extern Type tyvoid, tybyte, tysbyte, tyshort, tyushort, tyint, tyuint, tylong, tyulong;
Type*	newtype(int);
Type*	ptrto(Type*);
Type*	arrayof(Type*, vlong);
Type*	functype(Type*, Param*, int, int);
Type*	valisttype(void);
void	typeinit(void);
int	sametype(Type*, Type*);
int	isint(Type*);
int	isscalar(Type*);
int	issigned(Type*);
int	isagg(Type*);
Field*	findfield(Type*, char*);
extern Sym *curfn;

/* asm.c */
void	nakedfunc(Sym*, Param*, Pos);
void	toplevelasm(void);
void	writeasm(char*);
void	asminit(void);
Type*	bittype(Field*);
char*	aggname(Type*);
char*	genbitstore(char*, Field*, char*);
char	qbebase(Type*);
char*	qbeabi(Type*);
char*	qbeload(Type*);
char*	qbestore(Type*);
char*	typestr(Type*);

/* decl.c */
extern int level;
void	program(void);
Sym*	lookup(char*);
Sym*	declare(char*, int, int, Type*, Pos);
void	pushscope(void);
void	popscope(void);
int	istypename(void);
Type*	typename(void);
void	localdecl(void);
void	staticassert(void);

/* expr.c */
Node*	expr(void);
Node*	assignexpr(void);
Node*	condexpr(void);
vlong	intconst(void);
Node*	convert(Node*, Type*, Pos);
Node*	rvalue(Node*);
Node*	mknum(uvlong, Type*, Pos);
Node*	mknode(int, Type*, Pos);
int	islvalue(Node*);

/* decl.c: recovery */
jmp_buf*	setrecover(jmp_buf*);

/* init.c */
Init*	initializer(Type**);
void	staticinit(Sym*, Type*, Init*);
void	localinit(char*, Type*, Init*);

/* stmt.c */
void	funcbody(Sym*, Param*);

/* gen.c */
extern Buf body;
extern Buf allocs;
void	bprint(Buf*, char*, ...);
void	bputc(Buf*, int);
void	bwrite(Buf*, char*, usize);
void	emit(char*, ...);
char*	newtmp(void);
int	newlabel(void);
void	label(int);
void	jump(int);
void	branch(char*, int, int);
int	ended(void);
char*	genexpr(Node*);
void	gencond(Node*, int, int);
char*	genstr(char*, int);
char*	slot(Type*);
void	genbegin(void);
void	genfunc(Sym*, char*);
void	gendata(Sym*, uchar*, Type*, Reloc*);
void	genzero(char*, vlong);
void	genstore(char*, char*, Type*);
char*	genaddr(Node*);
void	flushdata(void);
extern Biobuf *out;
