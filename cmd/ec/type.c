/*
 * type.c: Ember's types (docs/ember.md, "Types"): sizes and alignments as
 * C's on x86-64 and AArch64, and how each is written in QBE's language.
 */
#include <u.h>
#include <libc.h>
#include <bio.h>
#include "ec.h"

Type tyvoid = {.kind = Tyvoid, .size = 0, .align = 1, .complete = 0};
Type tybyte = {.kind = Tybyte, .size = 1, .align = 1, .complete = 1};
Type tysbyte = {.kind = Tysbyte, .size = 1, .align = 1, .complete = 1};
Type tyshort = {.kind = Tyshort, .size = 2, .align = 2, .complete = 1};
Type tyushort = {.kind = Tyushort, .size = 2, .align = 2, .complete = 1};
Type tyint = {.kind = Tyint, .size = 4, .align = 4, .complete = 1};
Type tyuint = {.kind = Tyuint, .size = 4, .align = 4, .complete = 1};
Type tylong = {.kind = Tylong, .size = 8, .align = 8, .complete = 1};
Type tyulong = {.kind = Tyulong, .size = 8, .align = 8, .complete = 1};

static int ntypes;

Type*
newtype(int kind)
{
	Type *t;

	t = emalloc(sizeof *t);
	t->kind = kind;
	t->id = ++ntypes;
	return t;
}

Type*
ptrto(Type *base)
{
	Type *t;

	t = newtype(Typtr);
	t->base = base;
	t->size = 8;
	t->align = 8;
	t->complete = 1;
	return t;
}

/* n -1: the length isn't known yet */
Type*
arrayof(Type *base, vlong n)
{
	Type *t;

	t = newtype(Tyarray);
	t->base = base;
	t->n = n;
	t->align = base->align;
	if(n >= 0){
		t->size = n * base->size;
		t->complete = 1;
	}
	return t;
}

Type*
functype(Type *result, Param *params, int variadic, int noproto)
{
	Type *t;

	t = newtype(Tyfunc);
	t->base = result;
	t->params = params;
	t->variadic = variadic;
	t->noproto = noproto;
	t->size = 1;
	t->align = 1;
	return t;
}

int
isint(Type *t)
{
	return t->kind >= Tybyte && t->kind <= Tyulong;
}

int
isscalar(Type *t)
{
	return isint(t) || t->kind == Typtr;
}

int
issigned(Type *t)
{
	switch(t->kind){
	case Tysbyte:
	case Tyshort:
	case Tyint:
	case Tylong:
		return 1;
	}
	return 0;
}

int
isagg(Type *t)
{
	return t->kind == Tystruct || t->kind == Tyunion;
}

int
sametype(Type *a, Type *b)
{
	Param *p, *q;

	if(a == b)
		return 1;
	if(a->kind != b->kind)
		return 0;
	switch(a->kind){
	case Typtr:
		return sametype(a->base, b->base);
	case Tyarray:
		return (a->n == b->n || a->n < 0 || b->n < 0) && sametype(a->base, b->base);
	case Tyfunc:
		if(!sametype(a->base, b->base))
			return 0;
		if(a->noproto || b->noproto)
			return 1;
		if(a->variadic != b->variadic)
			return 0;
		for(p = a->params, q = b->params; p != nil && q != nil; p = p->next, q = q->next)
			if(!sametype(p->type, q->type))
				return 0;
		return p == nil && q == nil;
	case Tystruct:
	case Tyunion:
		return 0;	/* each struct is its own type */
	}
	return 1;
}

/* the QBE base type a value of t is held in: w or l */
char
qbebase(Type *t)
{
	if(t->size == 8 || t->kind == Typtr || t->kind == Tyarray || t->kind == Tyfunc || isagg(t))
		return 'l';
	return 'w';
}

/* as an argument, a parameter or a result */
char*
qbeabi(Type *t)
{
	switch(t->kind){
	case Tybyte:
		return "ub";
	case Tysbyte:
		return "sb";
	case Tyshort:
		return "sh";
	case Tyushort:
		return "uh";
	case Tyint:
	case Tyuint:
		return "w";
	}
	if(isagg(t))
		return smprint(":%s", aggname(t));
	return "l";
}

char*
qbeload(Type *t)
{
	switch(t->kind){
	case Tybyte:
		return "loadub";
	case Tysbyte:
		return "loadsb";
	case Tyshort:
		return "loadsh";
	case Tyushort:
		return "loaduh";
	case Tyint:
	case Tyuint:
		return "loadw";
	}
	return "loadl";
}

char*
qbestore(Type *t)
{
	switch(t->size){
	case 1:
		return "storeb";
	case 2:
		return "storeh";
	case 4:
		return "storew";
	}
	return "storel";
}

/* a type as a message names it */
char*
typestr(Type *t)
{
	switch(t->kind){
	case Tyvoid:
		return "void";
	case Tybyte:
		return "byte";
	case Tysbyte:
		return "sbyte";
	case Tyshort:
		return "short";
	case Tyushort:
		return "ushort";
	case Tyint:
		return "int";
	case Tyuint:
		return "uint";
	case Tylong:
		return "long";
	case Tyulong:
		return "ulong";
	case Typtr:
		if(t->base->kind == Tyfunc)
			return smprint("a pointer to a function returning %s", typestr(t->base->base));
		return smprint("%s *", typestr(t->base));
	case Tyarray:
		if(t->n < 0)
			return smprint("%s []", typestr(t->base));
		return smprint("%s [%lld]", typestr(t->base), t->n);
	case Tyfunc:
		return smprint("a function returning %s", typestr(t->base));
	case Tystruct:
		return t->tag != nil ? smprint("struct %s", t->tag) : "a struct";
	case Tyunion:
		return t->tag != nil ? smprint("union %s", t->tag) : "a union";
	}
	return "?";
}

static Type *valist;

/* a new file: its QBE types are its own, so nothing named in another's is kept */
void
typeinit(void)
{
	valist = nil;
}

/*
 * __builtin_va_list: what QBE's vastart writes (il.txt, "Variadic"): 24
 * bytes on x86-64, an array of one so that it's passed by its address as
 * System V's is; 32 on AArch64, a struct passed as AAPCS64's is.
 */
Type*
valisttype(void)
{
	Type *s;

	if(valist != nil)
		return valist;
	s = newtype(Tystruct);
	s->tag = "__va_list";
	s->size = machine == Mamd64 ? 24 : 32;
	s->align = 8;
	s->complete = 1;
	valist = machine == Mamd64 ? arrayof(s, 1) : s;
	return valist;
}
