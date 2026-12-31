/*
 * make.h: make (make(1), docs/design.md D21). The makefiles are read into
 * variables and rules (read.c, var.c), the goals' graph is made whole from
 * them (graph.c), and what's out of date in it is made (run.c). The words
 * of the language, $(patsubst ...) and the rest, are func.c's; everything
 * asked of the system is os.c's, which tests/host/makeos.c stands in for.
 */
typedef struct Buf Buf;
typedef struct Depset Depset;
typedef struct File File;
typedef struct Group Group;
typedef struct List List;
typedef struct Node Node;
typedef struct Pos Pos;
typedef struct Prule Prule;
typedef struct Recipe Recipe;
typedef struct Var Var;

struct Buf {
	char	*s;	/* always ends in a 0 once anything is in it: bufstr() */
	long	n;
	long	max;
};

struct List {
	char	**w;
	int	n;
	int	max;
};

struct Pos {
	char	*file;
	int	line;
};

/* where a variable's value came from: a later one wins over an earlier */
enum {
	Oundef,		/* looked for and not there */
	Odefault,
	Oenv,
	Ofile,
	Ocmd,		/* VAR=value on the command line */
	Olocal,		/* foreach's */
};

struct Var {
	Var	*next;
	char	*name;
	char	*val;
	uchar	origin;
	uchar	simple;		/* := : val is what it is, not to be expanded */
	uchar	export;
	uchar	append;		/* a target's own +=: after what it had without it */
	uchar	busy;		/* being expanded: one that refers to itself is caught */
	Pos	pos;
};

struct File {
	int	exists;
	vlong	mtime;
	u64	path;		/* the qid's: was the file changed, though in the same second? */
	u32	vers;
};

struct Recipe {
	char	**line;		/* as written: expanded when it's run */
	int	n;
	int	max;
	Pos	pos;
};

/* what one rule says a target depends on */
struct Depset {
	Depset	*next;
	List	dep;
	List	order;		/* after |: made first, but no reason to make the target */
	char	*second;	/* .SECONDEXPANSION: the text, to be expanded for the target */
	char	*stem;
};

/* targets one run of a recipe makes together (&:, or a pattern rule with several) */
struct Group {
	List	name;
	Node	*leader;	/* the one whose recipe it is; the others wait for it */
};

struct Prule {
	Prule	*next;
	List	target;		/* each with a % */
	char	*dep;		/* the prerequisites' text, its % not yet replaced */
	Recipe	*recipe;
	int	second;
	int	builtin;
	int	busy;		/* in the chain being tried */
};

enum {	/* Node.state */
	New,
	Visiting,
	Waiting,
	Running,
	Done,
};

struct Node {
	Node	*hash;
	char	*name;
	Depset	*sets;
	Recipe	*recipe;
	char	*stem;		/* $* */
	Var	*vars;		/* the target's own */
	Node	*parent;	/* who wanted it first: whose own variables it has too */
	Group	*group;
	Node	**dep;
	int	ndep;
	Node	**order;
	int	norder;
	uchar	istarget;	/* a rule names it as one */
	uchar	mentioned;	/* a rule names it at all */
	uchar	phony;
	uchar	precious;
	uchar	state;
	uchar	statted;
	uchar	changed;	/* made in this run: what depends on it is out of date */
	uchar	failed;
	uchar	ran;		/* its recipe was run */
	File	f;
	Pos	pos;
};

enum { Forever = 0x7FFFFFFF };	/* newer than any file: a time for what isn't one */

/* main.c */
extern int	aflag, iflag, kflag, nflag, sflag, njobs;
noreturn void	fatal(const char*, ...);
noreturn void	fatalat(Pos, const char*, ...);
void	warn(Pos, const char*, ...);

/* str.c */
void*	emalloc(usize);
void*	erealloc(void*, usize);
char*	estrdup(char*);
char*	estrndup(char*, long);
void	bufc(Buf*, int);
void	bufn(Buf*, char*, long);
void	bufs(Buf*, char*);
char*	bufstr(Buf*);
void	bufword(Buf*, char*, long);	/* with a blank before it, but for the first */
void	listadd(List*, char*);		/* the string itself, not a copy */
void	listsort(List*);
void	listfree(List*);		/* and its strings */
int	blank(int);
char*	skipblank(char*);
char*	nextword(char**, long*);	/* nil when there are no more */
void	words(List*, char*);
int	pmatch(char *pat, char *s, long n, char **stem, long *nstem);	/* nstem -1 if pat has no % */
char*	psubst(char *pat, char *stem, long nstem);

/* var.c */
extern Pos	here;		/* the line being read, or the recipe being run, for a message */
char*	expand(char*, Node*);	/* malloc'd */
void	expandto(Buf*, char*, long, Node*);
char*	skipref(char*);		/* from a $ to the last character of what it begins */
void	setvar(char *name, char *val, int op, int origin);
void	settarget(Node*, char *name, char *val, int op);
Var*	findvar(char*, long);	/* nil if it isn't set, in the environment neither */
void	varvalue(Buf*, char*, long, Node*);
void	exportvar(char*);
void	exportall(void);
Var*	pushvar(char *name);	/* foreach's: a variable for a while */
void	popvar(Var*);
extern int	autoexport;

/* func.c */
int	function(Buf*, char*, long, Node*);	/* 0 if the text isn't a function's call */
void	substref(Buf*, char *val, char *from, char *to);
void	glob(List*, char*);
int	isglob(char*);
int	callarg(Buf*, char*, long);	/* $(1) in what call expands */

/* read.c */
extern char	*firstgoal;
void	readmakefile(char*, int must);
void	readtext(char *name, char *text, int builtin);

/* graph.c */
extern Prule	*prules;
extern Node	**order;
extern int	norder;
Node*	node(char*);
Node*	findnode(char*);
void	addprule(Prule*);
void	visit(Node*, Node*);
void	depwords(char*, List*, List*);
int	autovar(Buf*, char*, long, Node*);	/* 0 if the name isn't an automatic variable's */
File*	filestat(Node*);
int	older(Node*, Node*);

/* run.c */
int	runall(void);		/* how many targets failed */
void	rundown(void);		/* wait for what's running */

/* os.c */
void	osinit(void);
int	osstat(char*, File*);
int	osreaddir(char*, List*);	/* the names in a directory; -1 if it can't be read */
char*	osread(char*, long*);		/* a file whole; nil if it can't be */
int	osremove(char*);
int	oschdir(char*);
char*	osgetenv(char*);
void	osputenv(char*, char*);
int	osrun(char*);			/* a line for rc: its pid */
int	oswait(char**);			/* the pid that ended, and its status, malloc'd; -1 if none */
char*	osshell(char*);			/* what a command prints, malloc'd */
int	osinterrupted(void);
int	oscpus(void);
char*	oscwd(void);
void	oswrite(int, char*, long);
