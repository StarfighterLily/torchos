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

static Sym *curfn;

static void statement(void);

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

	expect(Tlbrace, "to begin a block");
	pushscope();
	lev = level;
	old = setrecover(&here);
	while(tok.kind != Trbrace && tok.kind != Teof){
		if(setjmp(here)){
			while(level > lev)
				popscope();
			skipstmt();
			continue;
		}
		if(istypename() || tok.kind == Kstatic || tok.kind == Kextern || tok.kind == Ktypedef || tok.kind == Kstaticassert)
			localdecl();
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

	curfn = f;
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
		s->addr = slot(p->type);
		bprint(&allocs, "\t%s %s, %s\n", qbestore(p->type), t, s->addr);
	}
	if(f->type->variadic)
		bprint(&sig, "%s...", i ? ", " : "");
	compound();
	popscope();
	rt = f->type->base;
	if(!ended()){
		if(rt->kind == Tyvoid)
			emit("\tret\n");
		else
			emit("\tret 0\n");
	}
	genfunc(f, sig.s != nil ? sig.s : "");
	curfn = nil;
}
