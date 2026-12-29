/*
 * rc.h: the shell (docs/userland.md, "rc"), Plan 9's rc with lists, as
 * Torch has it. A line is lexed (lex.c) and parsed (syn.c) into a tree
 * of Nodes, which exec.c walks; words become lists of strings (word.c),
 * variables and functions live in var.c, patterns in glob.c, the
 * built-in commands in builtin.c, and a function's tree is printed back
 * as text by text.c.
 *
 * Memory: everything made for one command (tokens, the tree, the lists
 * its words become) comes from an arena that is released back to a mark
 * when the command is done (talloc, tmark, trelease). What outlives it
 * (variables, functions) is copied with malloc.
 */

#include <u.h>
#include <libc.h>

enum {
	GLOB	= 0x01,		/* in a word, before a * ? or [ that came unquoted: a pattern */
	Ndepth	= 400,		/* function calls in calls */
	Nfd	= 1024,
};

typedef struct Word Word;
typedef struct Node Node;
typedef struct Var Var;
typedef struct Fn Fn;
typedef struct Io Io;

/* a list of strings: what a word evaluates to, and what a variable holds */
struct Word {
	char	*s;
	Word	*next;
};

enum {
	/* words */
	Nword = 1,	/* a literal: s, with GLOB marks if unquoted */
	Ndollar,	/* $a: a's value */
	Ncount,		/* $#a */
	Nflat,		/* $"a */
	Nsub,		/* $a(b): a, the subscripts b */
	Nconcat,	/* a^b */
	Nbq,		/* `{a} */
	Nproc,		/* <{a}, or >{a} (fd0 1): the name of a pipe from a, or to it */
	Nlist,		/* (a b ...): the words in a's next chain */

	/* commands */
	Nsimple,	/* a: the words; r: the redirections */
	Nseq,		/* a; b */
	Nasync,		/* a & */
	Nandand,	/* a && b */
	Noror,		/* a || b */
	Npipe,		/* a |[fd0=fd1] b */
	Nbang,		/* ! a */
	Nsubshell,	/* @ a */
	Nbrace,		/* { a }, with redirections r */
	Nif,		/* if(a) b */
	Nifnot,		/* if not a */
	Nfor,		/* for(v in a) b; a nil and noin set for for(v) */
	Nwhile,		/* while(a) b */
	Nswitch,	/* switch(v){ a } */
	Ntwiddle,	/* ~ a: subject and patterns */
	Nfn,		/* fn a { b }; b nil to forget it */
	Nassign,	/* v=a, then b (nil: for good) */

	/* redirections, in a Node's r chain */
	Rwrite,		/* >[fd0] a */
	Rappend,	/* >>[fd0] a */
	Rread,		/* <[fd0] a */
	Rrdwr,		/* <>[fd0] a */
	Rhere,		/* <<[fd0] a: s is the text, a the tag (quoted: nothing in it is expanded) */
	Rdup,		/* >[fd0=fd1] */
	Rclose,		/* >[fd0=] */
};

struct Node {
	int	type;
	char	*s;		/* Nword's text, Rhere's */
	int	quoted;		/* Nword: some of it was quoted (so it is never a keyword) */
	int	noin;		/* Nfor: for(v) cmd, over $* */
	int	fd0, fd1;	/* redirections and pipes */
	Node	*a, *b;
	Node	*v;		/* Nfor's and Nassign's variable, Nswitch's subject */
	Node	*r;		/* redirections */
	Node	*next;		/* the next word in a list, or the next redirection */
};

struct Var {
	char	*name;
	Word	*val;		/* malloc'd */
	int	changed;	/* since it came from /env: a child must be told */
	Var	*next;
};

struct Fn {
	char	*name;
	char	*text;		/* malloc'd: fn name { ... }, as /env has it; nil once it's forgotten */
	Node	*body;		/* malloc'd: a copy of the tree; nil until it's wanted if it came from /env */
	int	changed;	/* since it came from /env: a child must be told */
	Fn	*next;
};

/* where input comes from: a file descriptor or a string */
struct Io {
	int	fd;		/* -1 for a string */
	char	*buf;
	long	n, i;
	int	interactive;	/* prompt before each line */
	int	eof;
	Io	*prev;
};

/* rc.c: memory, errors, the shell's state */
void*	talloc(usize);
char*	tstrdup(const char*);
void*	tmark(void);
void	trelease(void*);
void*	emalloc(usize);
char*	estrdup(const char*);
noreturn void	rcerror(const char*, ...);
noreturn void	abandon(void);
void	setstatus(const char*);
char*	getstatus(void);
int	truestatus(void);
enum {
	Ufd = 1,	/* undo: fd was saved as a dup of it */
	Uvar,		/* undo: var's value was val */
	Uproc,		/* undo: fd is the shell's end of the pipe to <{}'s or >{}'s process */
};
void	pushundo(int, int, Var*, Word*);
void	pushproc(int, int);
int	isproc(int);		/* a <{ }'s process, that undo will wait for */
int	nprocs(void);
void	forgetprocs(void);
void	undo(int);
int	undodepth(void);
extern int interactive;
extern volatile int interrupted;
extern int ifnot;
extern int depth;
extern char *argv0name;

/* lex.c */
enum {
	Tword = 1, Tnl, Teof, Tsemi, Tamp, Tandand, Toror, Tpipe, Tcaret, Tbq, Tdollar, Tcount, Tflat,
	Tlparen, Trparen, Tlbrace, Trbrace, Teq, Tredir, Tproc,
};
typedef struct Tok Tok;
struct Tok {
	int	type;
	char	*s;		/* Tword: the text, with GLOB marks */
	int	quoted;
	int	adjacent;	/* no blank before it: a free caret joins it to the word before */
	int	rtype;		/* Tredir: Rwrite... */
	int	fd0, fd1;	/* Tredir and Tpipe; Tproc's fd0 is Nproc's */
};
void	pushio(Io*);
void	popio(void);
Io*	newio(int, char*, int);
Io*	curio(void);
Tok*	lex(void);
Tok*	peek(void);
void	unlex(Tok*);
void	lexreset(void);
void	setprompting(int);
void	wanthere(Node*);	/* its text comes after this line */
int	iswordchar(int);
extern int lexdollar;

/* syn.c */
Node*	parseline(int*);	/* nil and *eof set at the end of input */
Node*	newnode(int);
Node*	copytree(Node*);

/* word.c */
Word*	newword(const char*, Word*);
Word*	eval(Node*);		/* a word's value, globbed */
Word*	evallist(Node*);	/* a chain of words, each globbed, joined */
Word*	evalnoglob(Node*);	/* GLOB marks kept: patterns */
int	count(Word*);
char*	flatten(Word*, char*);	/* joined by the separator */
Word*	copywords(Word*);	/* malloc'd */
void	freewords(Word*);
char*	unglob(const char*);	/* the marks taken out */
char*	heretext(Node*);	/* a here document's text, its variables expanded */

/* var.c */
Var*	lookvar(const char*);
Word*	getvar(const char*);
void	setvar(const char*, Word*);	/* the words are copied */
void	setvarstr(const char*, const char*);
void	localvar(const char*, Word*);	/* until undo */
Fn*	lookfn(const char*);
void	setfn(const char*, Node*);	/* nil forgets it */
void	importenv(void);
void	exportenv(void);
int	isidchar(int);

/* glob.c */
Word*	glob(char*, Word*);	/* the names a pattern matches, prepended, or the pattern unmarked */
int	match(const char*, const char*);	/* pattern with GLOB marks */

/* exec.c */
void	run(Node*);
noreturn void	runlast(Node*);	/* in a forked child: run and end with its status */
noreturn void	execute(Word*, Node*);
int	waitfor(int);
int	waitany(void);
void	endproc(int, int);
int	tryfork(int);
int	dofork(int);
void	doredir(Node*);

/* builtin.c */
typedef void Builtin(Word*);
Builtin*	lookbuiltin(const char*);
void	runstring(char*);
void	runfile(char*, Word*);

/* text.c */
char*	fntext(const char*, Node*);	/* fn name { ... }, in the arena */
char*	quoteword(const char*);	/* as it would be typed */
