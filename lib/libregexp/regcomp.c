#include <u.h>
#include <libc.h>
#include "regexp.h"
#include "regimpl.h"

/*
 * Compiling a regular expression: recursive descent straight into
 * instructions. What repeats a thing is known only after it, so room is
 * made before what was compiled for it, which relative jumps allow.
 */

enum {
	Maxdepth = 200,		/* ( ) inside ( ), each a few calls deep */
	Maxinst	= 100000,
};

typedef struct Comp Comp;
struct Comp {
	const char	*p;
	Reinst	*inst;
	int	ninst;
	int	ainst;
	Range	*range;
	int	nrange;
	int	arange;
	int	nsub;
	int	depth;
	int	nl;
	int	fold;		/* A and a are the same */
	char	*err;		/* the first thing wrong */
};

static void	alt(Comp*);

static void
bad(Comp *c, char *err)
{
	if(c->err == nil)
		c->err = err;
}

/* the next character, in r; its length, 0 at the end */
static int
next(Comp *c, Rune *r)
{
	int n;

	if(*c->p == 0)
		return 0;
	n = chartorune(r, c->p);
	c->p += n;
	return n;
}

/* an instruction at at, what's there and after moved up */
static void
insert(Comp *c, int at, int op, int arg, int n)
{
	Reinst *p;
	int a;

	if(c->ninst == Maxinst){
		bad(c, "pattern too long");
		return;
	}
	if(c->ninst == c->ainst){
		a = c->ainst != 0 ? 2*c->ainst : 32;
		if((p = realloc(c->inst, a*sizeof *p)) == nil){
			bad(c, "out of memory");
			return;
		}
		c->inst = p;
		c->ainst = a;
	}
	p = &c->inst[at];
	memmove(p+1, p, (c->ninst - at)*sizeof *p);
	c->ninst++;
	p->op = op;
	p->arg = arg;
	p->n = n;
}

static void
emit(Comp *c, int op, int arg, int n)
{
	insert(c, c->ninst, op, arg, n);
}

static void
putrange(Comp *c, Rune lo, Rune hi)
{
	Range *p;
	int a;

	if(c->nrange == c->arange){
		a = c->arange != 0 ? 2*c->arange : 16;
		if((p = realloc(c->range, a*sizeof *p)) == nil){
			bad(c, "out of memory");
			return;
		}
		c->range = p;
		c->arange = a;
	}
	c->range[c->nrange].lo = lo;
	c->range[c->nrange++].hi = hi;
}

/* a range, and when folding what of the other case is in it: ASCII's letters only */
static void
addrange(Comp *c, Rune lo, Rune hi)
{
	Rune a, b;

	putrange(c, lo, hi);
	if(!c->fold)
		return;
	a = lo > 'A' ? lo : 'A';
	b = hi < 'Z' ? hi : 'Z';
	if(a <= b)
		putrange(c, a + 'a' - 'A', b + 'a' - 'A');
	a = lo > 'a' ? lo : 'a';
	b = hi < 'z' ? hi : 'z';
	if(a <= b)
		putrange(c, a + 'A' - 'a', b + 'A' - 'a');
}

/* a character that means itself */
static void
literal(Comp *c, Rune r)
{
	int start;

	if(c->fold && ((r >= 'a' && r <= 'z') || (r >= 'A' && r <= 'Z'))){
		start = c->nrange;
		addrange(c, r, r);
		emit(c, Rclass, start, c->nrange - start);
	}else
		emit(c, Rrune, r, 0);
}

/* a character of a class, \ taken off */
static int
classrune(Comp *c, Rune *r)
{
	if(!next(c, r))
		return 0;
	if(*r == '\\' && !next(c, r))
		return 0;
	return 1;
}

/* [ ... ], the [ taken; a ] first in it is itself */
static void
class(Comp *c)
{
	Rune lo, hi;
	int op, start, first;

	op = Rclass;
	start = c->nrange;
	if(*c->p == '^'){
		c->p++;
		op = Rnclass;
		if(!c->nl)
			addrange(c, '\n', '\n');
	}
	for(first = 1; *c->p != ']' || first; first = 0){
		if(c->err != nil)
			return;
		if(!classrune(c, &lo)){
			bad(c, "[ with no ]");
			return;
		}
		hi = lo;
		if(c->p[0] == '-' && c->p[1] != ']' && c->p[1] != 0){
			c->p++;
			if(!classrune(c, &hi)){
				bad(c, "[ with no ]");
				return;
			}
			if(hi < lo){
				bad(c, "a range in [ ] goes backwards");
				return;
			}
		}
		addrange(c, lo, hi);
	}
	c->p++;
	emit(c, op, start, c->nrange - start);
}

/* one thing to match */
static void
atom(Comp *c)
{
	Rune r;
	int g;

	next(c, &r);
	switch(r){
	case '(':
		if(c->nsub == NSUBEXP || c->depth == Maxdepth){
			bad(c, "too many ( )");
			return;
		}
		c->depth++;
		g = c->nsub++;
		emit(c, Rsave, 2*g, 0);
		alt(c);
		if(*c->p != ')'){
			bad(c, "( with no )");
			return;
		}
		c->p++;
		c->depth--;
		emit(c, Rsave, 2*g + 1, 0);
		return;
	case '.':
		emit(c, c->nl ? Ranynl : Rany, 0, 0);
		return;
	case '^':
		emit(c, Rbol, 0, 0);
		return;
	case '$':
		emit(c, Reol, 0, 0);
		return;
	case '[':
		class(c);
		return;
	case '*':
	case '+':
	case '?':
		bad(c, "* + or ? with nothing before it");
		return;
	case '\\':
		if(!next(c, &r)){
			bad(c, "\\ at the end");
			return;
		}
		break;
	}
	literal(c, r);
}

/*
 * A thing and what repeats it. e+ is e and a choice of e again; e* is
 * (e+)?, which, unlike a loop tested at its top, does as backtracking
 * would when e can match nothing.
 */
static void
rep(Comp *c)
{
	int at, op;

	at = c->ninst;
	atom(c);
	while(c->err == nil && ((op = *c->p) == '*' || op == '+' || op == '?')){
		c->p++;
		if(op != '?')
			emit(c, Rsplit, at - c->ninst, 1);
		if(op != '+' && c->err == nil)
			insert(c, at, Rsplit, 1, c->ninst - at + 1);
	}
}

static void
cat(Comp *c)
{
	while(c->err == nil && *c->p != 0 && *c->p != '|' && *c->p != ')')
		rep(c);
}

static void
alt(Comp *c)
{
	int start, jump, njump, *jumps, *p;

	/* each choice but the last begins with a split past it and ends with a jump to the end */
	jumps = nil;
	njump = 0;
	start = c->ninst;
	cat(c);
	while(c->err == nil && *c->p == '|'){
		c->p++;
		insert(c, start, Rsplit, 1, c->ninst - start + 2);
		jump = c->ninst;
		emit(c, Rjmp, 0, 0);
		if((p = realloc(jumps, (njump+1)*sizeof *p)) == nil){
			bad(c, "out of memory");
			break;
		}
		jumps = p;
		jumps[njump++] = jump;
		start = c->ninst;
		cat(c);
	}
	if(c->err == nil)
		for(int i = 0; i < njump; i++)
			c->inst[jumps[i]].arg = c->ninst - jumps[i];
	free(jumps);
}

static Reprog*
compile(const char *s, int lit, int nl, int fold)
{
	Comp c;
	Reprog *p;
	Rune r;

	memset(&c, 0, sizeof c);
	c.p = s;
	c.nl = nl;
	c.fold = fold;
	c.nsub = 1;
	emit(&c, Rsave, 0, 0);
	if(lit)
		while(c.err == nil && next(&c, &r))
			emit(&c, Rrune, r, 0);
	else{
		alt(&c);
		if(*c.p == ')')
			bad(&c, ") with no (");
	}
	emit(&c, Rsave, 1, 0);
	emit(&c, Rmatch, 0, 0);
	p = nil;
	if(c.err == nil){
		p = malloc(sizeof *p + c.ninst*sizeof c.inst[0] + c.nrange*sizeof c.range[0]);
		if(p == nil)
			bad(&c, "out of memory");
	}
	if(p != nil){
		p->ninst = c.ninst;
		p->nsub = c.nsub;
		p->inst = (Reinst*)(p + 1);
		p->range = (Range*)(p->inst + c.ninst);
		memmove(p->inst, c.inst, c.ninst*sizeof c.inst[0]);
		if(c.nrange != 0)
			memmove(p->range, c.range, c.nrange*sizeof c.range[0]);
		p->first = p->inst[1].op == Rrune && p->inst[1].arg < Runeself ? p->inst[1].arg : -1;
	}
	free(c.inst);
	free(c.range);
	if(c.err != nil)
		werrstr("regular expression: %s", c.err);
	return p;
}

Reprog*
regcomp(const char *s)
{
	return compile(s, 0, 0, 0);
}

Reprog*
regcomplit(const char *s)
{
	return compile(s, 1, 0, 0);
}

Reprog*
regcompnl(const char *s)
{
	return compile(s, 0, 1, 0);
}

Reprog*
regcompi(const char *s)
{
	return compile(s, 0, 0, 1);
}
