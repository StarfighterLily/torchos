/*
 * stmt.c: a function's body (docs/ember.md, "Expressions and statements",
 * "Functions"): its statements, written as QBE's blocks as they're read,
 * and its local declarations, each a stack slot QBE makes a register of
 * where it can.
 */
#include <u.h>
#include <libc.h>
#include <bio.h>
#include "ec.h"

typedef struct Loop Loop;
typedef struct Switch Switch;
typedef struct Label Label;

/* where break and continue go */
struct Loop {
	int	brk;
	int	cont;	/* -1 in a switch: the loop around's */
	Loop	*up;
};

struct Switch {
	Type	*type;
	uvlong	*vals;
	int	*labels;
	int	ncase;
	int	cap;
	int	deflabel;
	Pos	defpos;
	Switch	*up;
};

struct Label {
	char	*name;
	int	n;
	int	defined;
	Pos	used;
	Label	*next;
};

Sym *curfn;
static Loop *loops;
static Switch *switches;
static Label *labels;

static void statement(void);
static void compound(void);

static int
namedlabel(char *name, Pos p)
{
	Label *l;

	for(l = labels; l != nil; l = l->next)
		if(strcmp(l->name, name) == 0)
			return l->n;
	l = emalloc(sizeof *l);
	l->name = name;
	l->n = newlabel();
	l->used = p;
	l->next = labels;
	labels = l;
	return l->n;
}

static Node*
condition(char *what)
{
	Node *n;

	expect(Tlparen, what);
	n = rvalue(expr());
	expect(Trparen, "to end the condition");
	if(!isscalar(n->type))
		error(n->pos, "a condition of %s", typestr(n->type));
	return n;
}

static void
loopbody(int brk, int cont)
{
	Loop l;

	l.brk = brk;
	l.cont = cont;
	l.up = loops;
	loops = &l;
	statement();
	loops = l.up;
}

static void
ifstmt(void)
{
	Node *c;
	int yes, no, end;

	c = condition("after if");
	yes = newlabel();
	no = newlabel();
	gencond(c, yes, no);
	label(yes);
	statement();
	if(got(Kelse)){
		end = newlabel();
		jump(end);
		label(no);
		statement();
		jump(end);
		label(end);
	}else{
		jump(no);
		label(no);
	}
}

static void
whilestmt(void)
{
	Node *c;
	int top, in, end;

	top = newlabel();
	in = newlabel();
	end = newlabel();
	jump(top);
	label(top);
	c = condition("after while");
	gencond(c, in, end);
	label(in);
	loopbody(end, top);
	jump(top);
	label(end);
}

static void
dostmt(void)
{
	Node *c;
	int top, test, end;

	top = newlabel();
	test = newlabel();
	end = newlabel();
	jump(top);
	label(top);
	loopbody(end, test);
	if(tok.kind != Kwhile)
		syntax(tok.pos, "while expected after do's statement");
	next();
	jump(test);
	label(test);
	c = condition("after do's while");
	gencond(c, top, end);
	expect(Tsemi, "after do's while");
	label(end);
}

static void
forstmt(void)
{
	Node *c, *step;
	int top, in, next_, end;

	expect(Tlparen, "after for");
	pushscope();
	if(istypename() || tok.kind == Kstatic)
		localdecl();
	else{
		if(tok.kind != Tsemi)
			genexpr(expr());
		expect(Tsemi, "after for's start");
	}
	top = newlabel();
	in = newlabel();
	next_ = newlabel();
	end = newlabel();
	c = nil;
	if(tok.kind != Tsemi){
		c = rvalue(expr());
		if(!isscalar(c->type))
			error(c->pos, "a condition of %s", typestr(c->type));
	}
	expect(Tsemi, "after for's condition");
	step = nil;
	if(tok.kind != Trparen)
		step = expr();
	expect(Trparen, "to end for's parentheses");
	jump(top);
	label(top);
	if(c != nil)
		gencond(c, in, end);
	else
		jump(in);
	label(in);
	loopbody(end, next_);
	jump(next_);
	label(next_);
	if(step != nil)
		genexpr(step);
	jump(top);
	label(end);
	popscope();
}

static void
switchstmt(void)
{
	Node *c;
	Switch sw;
	Loop l;
	char *v, *t;
	int dispatch, end, i, nextl;

	c = condition("after switch");
	if(!isint(c->type)){
		error(c->pos, "a switch on %s", typestr(c->type));
		c = mknum(0, &tyint, c->pos);
	}
	if(c->type->size < 4)
		c = convert(c, &tyint, c->pos);
	memset(&sw, 0, sizeof sw);
	sw.type = c->type;
	sw.deflabel = -1;
	sw.up = switches;
	switches = &sw;
	v = genexpr(c);
	dispatch = newlabel();
	end = newlabel();
	jump(dispatch);
	l.brk = end;
	l.cont = loops != nil ? loops->cont : -1;
	l.up = loops;
	loops = &l;
	statement();
	loops = l.up;
	switches = sw.up;
	jump(end);
	label(dispatch);
	for(i = 0; i < sw.ncase; i++){
		t = newtmp();
		emit("\t%s =w ceq%c %s, %lld\n", t, qbebase(sw.type), v, (vlong)sw.vals[i]);
		nextl = newlabel();
		branch(t, sw.labels[i], nextl);
		label(nextl);
	}
	jump(sw.deflabel >= 0 ? sw.deflabel : end);
	label(end);
}

static void
casestmt(Pos p)
{
	Switch *sw;
	vlong v;
	int i, n;

	v = intconst();
	expect(Tcolon, "after case's value");
	sw = switches;
	if(sw == nil){
		error(p, "case outside a switch");
		return;
	}
	v = sw->type->size == 4 ? (issigned(sw->type) ? (vlong)(s32)v : (vlong)(u32)v) : v;
	for(i = 0; i < sw->ncase; i++)
		if(sw->vals[i] == (uvlong)v){
			error(p, "case %lld twice in a switch", v);
			return;
		}
	if(sw->ncase == sw->cap){
		sw->cap = sw->cap ? sw->cap*2 : 16;
		sw->vals = realloc(sw->vals, sw->cap * sizeof sw->vals[0]);
		sw->labels = realloc(sw->labels, sw->cap * sizeof sw->labels[0]);
	}
	n = newlabel();
	sw->vals[sw->ncase] = v;
	sw->labels[sw->ncase++] = n;
	jump(n);
	label(n);
}

/* skip to the end of the statement an error was in */
static void
skipstmt(void)
{
	int depth;

	depth = 0;
	for(; tok.kind != Teof; next()){
		if(tok.kind == Tlbrace)
			depth++;
		else if(tok.kind == Trbrace){
			if(depth == 0)
				return;
			if(--depth == 0){
				next();
				return;
			}
		}else if(tok.kind == Tsemi && depth == 0){
			next();
			return;
		}
	}
}

static void
compound(void)
{
	jmp_buf here, *old;
	int lev;
	Loop *lp;
	Switch *sw;

	expect(Tlbrace, "to begin a block");
	pushscope();
	lev = level;
	lp = loops;
	sw = switches;
	old = setrecover(&here);
	while(tok.kind != Trbrace && tok.kind != Teof){
		if(setjmp(here)){
			/* the loops and switches the error left were on the stack it unwound */
			loops = lp;
			switches = sw;
			while(level > lev)
				popscope();
			skipstmt();
			continue;
		}
		if(istypename() || tok.kind == Kstatic || tok.kind == Kextern || tok.kind == Ktypedef || tok.kind == Kstaticassert)
			localdecl();
		else if(tok.kind == Tname && lookup(tok.s) == nil && peek().kind == Tname)
			syntax(tok.pos, "%s isn't a type", tok.s);
		else
			statement();
	}
	setrecover(old);
	popscope();
	expect(Trbrace, "to end a block");
}

static void
returnstmt(Pos p)
{
	Type *rt;
	Node *n;
	char *v;

	rt = curfn->type->base;
	if(got(Tsemi)){
		if(rt->kind != Tyvoid)
			error(p, "return without a value from a function returning %s", typestr(rt));
		emit("\tret\n");
		return;
	}
	n = expr();
	expect(Tsemi, "after return");
	if(rt->kind == Tyvoid){
		error(p, "return with a value from a void function");
		genexpr(n);
		emit("\tret\n");
		return;
	}
	n = convert(n, rt, p);
	v = genexpr(n);
	emit("\tret %s\n", v);
}

static void
statement(void)
{
	Pos p;
	Node *n;

	p = tok.pos;
	switch(tok.kind){
	case Tlbrace:
		compound();
		return;
	case Tsemi:
		next();
		return;
	case Kreturn:
		next();
		returnstmt(p);
		return;
	case Kif:
		next();
		ifstmt();
		return;
	case Kwhile:
		next();
		whilestmt();
		return;
	case Kdo:
		next();
		dostmt();
		return;
	case Kfor:
		next();
		forstmt();
		return;
	case Kswitch:
		next();
		switchstmt();
		return;
	case Kcase:
		next();
		casestmt(p);
		statement();
		return;
	case Kdefault:
		next();
		expect(Tcolon, "after default");
		if(switches == nil)
			error(p, "default outside a switch");
		else if(switches->deflabel >= 0)
			error(p, "two defaults in a switch");
		else{
			switches->deflabel = newlabel();
			jump(switches->deflabel);
			label(switches->deflabel);
		}
		statement();
		return;
	case Kbreak:
		next();
		expect(Tsemi, "after break");
		if(loops == nil)
			error(p, "break outside a loop or a switch");
		else
			jump(loops->brk);
		return;
	case Kcontinue:
		next();
		expect(Tsemi, "after continue");
		if(loops == nil || loops->cont < 0)
			error(p, "continue outside a loop");
		else
			jump(loops->cont);
		return;
	case Kgoto:
		next();
		if(tok.kind != Tname)
			syntax(tok.pos, "a label expected after goto");
		jump(namedlabel(tok.s, tok.pos));
		next();
		expect(Tsemi, "after goto's label");
		return;
	case Kelse:
		syntax(p, "else without an if");
	case Tname:
		if(peek().kind == Tcolon){
			char *name;
			Label *l;
			int n;

			name = tok.s;
			next();
			next();
			n = namedlabel(name, p);
			for(l = labels; l != nil; l = l->next)
				if(strcmp(l->name, name) == 0){
					if(l->defined)
						error(p, "label %s defined twice", name);
					l->defined = 1;
				}
			jump(n);
			label(n);
			if(tok.kind == Trbrace)
				return;
			statement();
			return;
		}
		break;
	}
	n = expr();
	expect(Tsemi, "after an expression");
	genexpr(n);
}

void
funcbody(Sym *f, Param *ps)
{
	Buf sig;
	Param *p;
	Sym *s;
	char *t;
	int i;
	Type *rt;
	Label *l;

	curfn = f;
	labels = nil;
	loops = nil;
	switches = nil;
	genbegin();
	memset(&sig, 0, sizeof sig);
	pushscope();
	for(p = ps, i = 0; p != nil; p = p->next, i++){
		t = smprint("%%.p%d", i);
		bprint(&sig, "%s%s %s", i ? ", " : "", qbeabi(p->type), t);
		if(p->name == nil){
			error(p->pos, "a parameter without a name in a function's definition");
			continue;
		}
		s = declare(p->name, Svar, Sparam, p->type, p->pos);
		if(isagg(p->type)){
			/* QBE gives the callee a copy of its own, at this address */
			s->addr = t;
			continue;
		}
		s->addr = slot(p->type);
		bprint(&allocs, "\t%s %s, %s\n", qbestore(p->type), t, s->addr);
	}
	if(f->type->variadic)
		bprint(&sig, "%s...", i ? ", " : "");
	compound();
	popscope();
	for(l = labels; l != nil; l = l->next)
		if(!l->defined)
			error(l->used, "label %s isn't defined", l->name);
	rt = f->type->base;
	if(!ended()){
		if(rt->kind == Tyvoid)
			emit("\tret\n");
		else if(isagg(rt))
			emit("\tret %s\n", slot(rt));
		else
			emit("\tret 0\n");
	}
	genfunc(f, sig.s != nil ? sig.s : "");
	curfn = nil;
}
