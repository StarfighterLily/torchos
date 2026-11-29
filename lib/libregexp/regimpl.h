/*
 * regimpl.h: a compiled regular expression, for regcomp.c and regexec.c.
 * Jumps are relative to the instruction they're in.
 */

enum {
	Rrune,			/* arg: the character */
	Rany,			/* any character but a newline */
	Ranynl,
	Rclass,			/* arg, n: the first of n ranges */
	Rnclass,		/* not in them */
	Rbol,
	Reol,
	Rsplit,			/* arg: first choice; n: second */
	Rjmp,			/* arg */
	Rsave,			/* arg: the slot, 2g and 2g+1 group g's ends */
	Rmatch,
};

typedef struct Reinst Reinst;
struct Reinst {
	int	op;
	int	arg;
	int	n;
};

typedef struct Range Range;
struct Range {
	Rune	lo;
	Rune	hi;
};

struct Reprog {
	int	ninst;
	int	nsub;		/* groups, with the match itself */
	int	first;		/* the byte every match starts with, or -1 */
	Reinst	*inst;		/* then the ranges, all in the one allocation */
	Range	*range;
};
