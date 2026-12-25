/*
 * decl.c: declarations (docs/ember.md, "Declarations"): specifiers,
 * declarators, the scopes of names, and a file's declarations one after
 * another. A syntax error goes back to where the statement or the
 * declaration it's in can be skipped.
 */
#include <u.h>
#include <libc.h>
#include <bio.h>
#include "ec.h"

enum {
	Nhash	= 1024,
};

typedef struct Spec Spec;
struct Spec {
	int	storage;
	int	istypedef;
	int	isconst;
	int	naked;
	Type	*type;
	Pos	pos;
};

int level;
Biobuf *out;
static Sym *names[Nhash];
static Sym *tags[Nhash];
static jmp_buf *recover;
static Sym *globals;
static int nstatics;

static uint
hash(char *s)
{
	uint h;

	h = 0;
	while(*s)
		h = h*31 + (uchar)*s++;
	return h % Nhash;
}

Sym*
lookup(char *name)
{
	Sym *s;

	for(s = names[hash(name)]; s != nil; s = s->next)
		if(strcmp(s->name, name) == 0)
			return s;
	return nil;
}

void
pushscope(void)
{
	level++;
}

void
popscope(void)
{
	Sym **h;
	int i;

	for(i = 0; i < Nhash; i++){
		h = &names[i];
		while(*h != nil && (*h)->level == level)
			*h = (*h)->next;
		h = &tags[i];
		while(*h != nil && (*h)->level == level)
			*h = (*h)->next;
	}
	level--;
}

/* struct, union and enum tags: names of their own */

static Sym*
taglookup(char *name)
{
	Sym *s;

	for(s = tags[hash(name)]; s != nil; s = s->next)
		if(strcmp(s->name, name) == 0)
			return s;
	return nil;
}

static Sym*
tagdeclare(char *name, Type *t, Pos pos)
{
	Sym *s;
	uint h;

	s = emalloc(sizeof *s);
	s->name = name;
	s->type = t;
	s->pos = pos;
	s->level = level;
	h = hash(name);
	s->next = tags[h];
	tags[h] = s;
	return s;
}

/*
 * an AArch64 register's name (x16, w0, d1, sp...)? QBE writes a symbol as
 * it's named, and the assembler would take bl x16 for a branch to the
 * register: such a static is named .Lx16.N, as cproc's (ports/cproc/torch.diff)
 */
static int
regname(char *s)
{
	static char *regs[] = {"sp", "wsp", "xzr", "wzr", "lr", "fp", "ip0", "ip1"};
	int i;

	for(i = 0; i < (int)nelem(regs); i++)
		if(strcmp(s, regs[i]) == 0)
			return 1;
	if(strchr("xwbhsdqvzp", s[0]) == nil || s[0] == 0 || (s[1] < '0' || s[1] > '9'))
		return 0;
	return s[2] == 0 || (s[2] >= '0' && s[2] <= '9' && s[3] == 0);
}

static Sym*
newsym(char *name, int kind, int storage, Type *type, Pos pos)
{
	Sym *s;
	uint h;

	s = emalloc(sizeof *s);
	s->name = name;
	s->kind = kind;
	s->storage = storage;
	s->type = type;
	s->pos = pos;
	s->level = level;
	if(level == 0 && storage == Sstatic && regname(name))
		s->asmname = smprint(".L%s.%d", name, ++nstatics);
	else if(level == 0 || storage == Sextern)
		s->asmname = name;
	if(level == 0 && kind == Svar){
		s->nextglobal = globals;
		globals = s;
	}
	h = hash(name);
	s->next = names[h];
	names[h] = s;
	return s;
}

/* a name declared here; the same declaration again is the one there was */
Sym*
declare(char *name, int kind, int storage, Type *type, Pos pos)
{
	Sym *s;

	s = lookup(name);
	if(s != nil && s->level == level && s->kind != Sbuiltin){
		if(s->kind != kind || !sametype(s->type, type) || (kind == Stypedef && !sametype(s->type, type)))
			error(pos, "%s declared again differently (as %s, first as %s)", name, typestr(type), typestr(s->type));
		else if(kind == Svar && level > 0 && storage != Sextern)
			error(pos, "%s declared twice here", name);
		if(s->type->kind == Tyarray && s->type->n < 0 && type->kind == Tyarray && type->n >= 0)
			s->type = type;
		return s;
	}
	return newsym(name, kind, storage, type, pos);
}

void
syntax(Pos p, char *fmt, ...)
{
	va_list arg;
	char *s;

	va_start(arg, fmt);
	s = vsmprint(fmt, arg);
	va_end(arg);
	error(p, "%s", s);
	free(s);
	longjmp(*recover, 1);
}

/* __attribute__((...)): nothing to Ember */
static void
attributes(void)
{
	int depth;

	while(tok.kind == Kattribute){
		next();
		expect(Tlparen, "after __attribute__");
		for(depth = 1; depth > 0 && tok.kind != Teof; next()){
			if(tok.kind == Tlparen)
				depth++;
			else if(tok.kind == Trparen)
				depth--;
		}
	}
}

int
istypename(void)
{
	Sym *s;

	switch(tok.kind){
	case Kint: case Kuint: case Kshort: case Kushort: case Kbyte: case Ksbyte: case Kchar:
	case Klong: case Kulong: case Kvoid: case Ksigned: case Kunsigned: case Kstruct: case Kunion:
	case Kenum: case Kconst: case Kvalist:
		return 1;
	case Tname:
		s = lookup(tok.s);
		return s != nil && s->kind == Stypedef;
	}
	return 0;
}

static Type *declarator(Type*, char**, Pos*, Param**);
static int specifiers(Spec*);

static vlong
alignup(vlong n, int a)
{
	return (n + a - 1) / a * a;
}

/* a struct's or a union's fields, after its {, and where each goes */
static void
fields(Type *t)
{
	Field *first, **last, *f;
	Spec sp;
	Type *ft;
	char *name;
	Pos pos;
	vlong bit, size, unit, w;
	int align;

	first = nil;
	last = &first;
	while(tok.kind != Trbrace && tok.kind != Teof){
		if(tok.kind == Kstaticassert){
			staticassert();
			continue;
		}
		if(!specifiers(&sp))
			syntax(tok.pos, "a field's type expected, not %s", tokname(tok.kind));
		for(;;){
			name = nil;
			pos = tok.pos;
			ft = sp.type;
			if(tok.kind != Tcolon)
				ft = declarator(sp.type, &name, &pos, nil);
			f = emalloc(sizeof *f);
			if(got(Tcolon)){
				w = intconst();
				f->bitfield = 1;
				if(!isint(ft)){
					error(pos, "a bit-field of %s", typestr(ft));
					ft = &tyint;
				}else if(w < 0 || w > 8*ft->size){
					error(pos, "a bit-field of %lld bits in %s", w, typestr(ft));
					w = 1;
				}else if(w == 0 && name != nil)
					error(pos, "a bit-field of no bits with a name");
				f->bits = w;
			}else if(ft->kind == Tyfunc)
				error(pos, "a field can't be a function");
			else if(!ft->complete)
				error(pos, "a field of %s, whose size isn't known", typestr(ft));
			f->name = name;
			f->type = ft;
			*last = f;
			last = &f->next;
			if(!got(Tcomma))
				break;
		}
		expect(Tsemi, "after a field");
	}
	/*
	 * C's layout on both machines (System V's and AAPCS64's): a bit-field
	 * goes where the last ended unless it would straddle a unit of its
	 * type; a width of 0 goes to the next unit; a bit-field without a
	 * name doesn't make the struct's alignment on x86-64, but does on
	 * AArch64 (AAPCS64 counts every bit-field's type).
	 */
	bit = size = 0;
	align = 1;
	for(f = first; f != nil; f = f->next){
		if((!f->bitfield || f->name != nil || machine == Marm64) && f->type->align > align)
			align = f->type->align;
		unit = 8*f->type->size;
		if(t->kind == Tyunion){
			f->off = 0;
			w = f->bitfield ? (f->bits + 7) / 8 : f->type->size;
			if(w > size)
				size = w;
			continue;
		}
		if(f->bitfield){
			if(f->bits == 0 || bit / unit != (bit + f->bits - 1) / unit)
				bit = alignup(bit, unit);
			f->off = bit / unit * f->type->size;
			f->bitoff = bit - 8*f->off;
			bit += f->bits;
		}else{
			bit = alignup(bit, 8*f->type->align);
			f->off = bit / 8;
			bit += 8*f->type->size;
		}
	}
	if(t->kind != Tyunion)
		size = (bit + 7) / 8;
	t->fields = first;
	t->align = align;
	t->size = alignup(size, align);
	t->complete = 1;
}

/* struct or union, a tag, and perhaps its fields */
static Type*
structspec(int kind)
{
	char *tag;
	Sym *s;
	Type *t;
	Pos p;

	p = tok.pos;
	next();
	attributes();
	tag = nil;
	if(tok.kind == Tname){
		tag = tok.s;
		next();
	}else if(tok.kind != Tlbrace)
		syntax(tok.pos, "a struct's name or its fields expected");
	if(tok.kind == Tlbrace){
		t = nil;
		if(tag != nil && (s = taglookup(tag)) != nil && s->level == level){
			if(s->type->kind != kind)
				error(p, "%s is a struct and a union", tag);
			else if(s->type->complete)
				error(p, "struct %s is defined twice", tag);
			else
				t = s->type;
		}
		if(t == nil){
			t = newtype(kind);
			t->tag = tag;
			t->align = 1;
			if(tag != nil)
				tagdeclare(tag, t, p);
		}
		next();
		fields(t);
		expect(Trbrace, "to end the fields");
		attributes();
		return t;
	}
	s = taglookup(tag);
	if(s != nil){
		if(s->type->kind != kind)
			error(p, "%s is not a %s", tag, kind == Tystruct ? "struct" : "union");
		return s->type;
	}
	t = newtype(kind);
	t->tag = tag;
	t->align = 1;
	tagdeclare(tag, t, p);
	return t;
}

/* enum: names for ints */
static Type*
enumspec(void)
{
	char *name;
	vlong v;
	Sym *s;
	Pos p;

	next();
	if(tok.kind == Tname){
		if(taglookup(tok.s) == nil)
			tagdeclare(tok.s, &tyint, tok.pos);
		next();
	}
	if(!got(Tlbrace))
		return &tyint;
	v = 0;
	while(tok.kind == Tname){
		name = tok.s;
		p = tok.pos;
		next();
		if(got(Tassign))
			v = intconst();
		if(v != (vlong)(s32)v && v != (vlong)(u32)v)
			error(p, "%s is %lld, more than an int", name, v);
		s = declare(name, Sconst, Snone, &tyint, p);
		s->value = (s32)v;
		v++;
		if(!got(Tcomma))
			break;
	}
	expect(Trbrace, "to end an enum");
	return &tyint;
}

/* static_assert(constant[, "message"]); */
void
staticassert(void)
{
	Pos p;
	vlong v;
	char *msg;

	p = tok.pos;
	next();
	expect(Tlparen, "after static_assert");
	v = intconst();
	msg = nil;
	if(got(Tcomma)){
		if(tok.kind != Tstr)
			syntax(tok.pos, "static_assert's message must be a string");
		msg = tok.s;
		while(tok.kind == Tstr)
			next();
	}
	expect(Trparen, "to end static_assert");
	expect(Tsemi, "after static_assert");
	if(v == 0)
		error(p, msg != nil ? "static assertion failed: %s" : "static assertion failed", msg);
}

/* the words that make a type, counted, then made one type (docs/ember.md's table) */
static int
specifiers(Spec *sp)
{
	int any, nsigned, nunsigned, nshort, nlong, nint, nchar, other;
	Type *named;
	Sym *s;
	Pos p;

	memset(sp, 0, sizeof *sp);
	sp->pos = tok.pos;
	any = nsigned = nunsigned = nshort = nlong = nint = nchar = 0;
	named = nil;
	other = -1;
	for(;;){
		p = tok.pos;
		switch(tok.kind){
		case Ktypedef:
			sp->istypedef = 1;
			break;
		case Kextern:
			sp->storage = Sextern;
			break;
		case Kstatic:
			sp->storage = Sstatic;
			break;
		case Kconst:
			sp->isconst = 1;
			break;
		case Knaked:
			sp->naked = 1;
			break;
		case Knoreturn:
			break;
		case Kattribute:
			attributes();
			any = 1;
			continue;
		case Ksigned:
			nsigned++;
			break;
		case Kunsigned:
			nunsigned++;
			break;
		case Kshort:
			nshort++;
			break;
		case Klong:
			nlong++;
			break;
		case Kint:
			nint++;
			break;
		case Kchar:
			nchar++;
			break;
		case Kvoid: case Kuint: case Kushort: case Kbyte: case Ksbyte: case Kulong:
			/* typedef unsigned int uint;: u.h naming one of Ember's own types */
			if(sp->istypedef && tok.kind != Kvoid && (other >= 0 || named != nil || nsigned + nunsigned + nshort + nlong + nint + nchar > 0)
			&& (peek().kind == Tsemi || peek().kind == Tcomma))
				goto done;
			if(other >= 0 || named != nil)
				error(p, "two types in one declaration");
			other = tok.kind;
			break;
		case Kstruct:
		case Kunion:
		case Kenum:
		case Kvalist:
			if(other >= 0 || named != nil || nsigned + nunsigned + nshort + nlong + nint + nchar > 0)
				error(p, "two types in one declaration");
			if(tok.kind == Kenum)
				named = enumspec();
			else if(tok.kind == Kvalist){
				named = valisttype();
				next();
			}else
				named = structspec(tok.kind == Kstruct ? Tystruct : Tyunion);
			any = 1;
			continue;
		case Knotember:
			syntax(p, "%s is not in Ember", tok.s);
		case Tname:
			s = lookup(tok.s);
			if(s == nil || s->kind != Stypedef || named != nil || other >= 0
			|| nsigned + nunsigned + nshort + nlong + nint + nchar > 0)
				goto done;
			named = s->type;
			break;
		default:
			goto done;
		}
		any = 1;
		next();
	}
done:
	if(named != nil)
		sp->type = named;
	else if(other >= 0){
		if(nsigned + nunsigned + nshort + nlong + nint + nchar > 0)
			error(sp->pos, "%s with other words of a type", tokname(other));
		switch(other){
		case Kvoid: sp->type = &tyvoid; break;
		case Kuint: sp->type = &tyuint; break;
		case Kushort: sp->type = &tyushort; break;
		case Kbyte: sp->type = &tybyte; break;
		case Ksbyte: sp->type = &tysbyte; break;
		case Kulong: sp->type = &tyulong; break;
		}
	}else if(nchar){
		if(nshort + nlong + nint > 0 || nsigned + nunsigned > 1)
			error(sp->pos, "char with other words of a type");
		sp->type = nsigned ? &tysbyte : &tybyte;
	}else if(nshort){
		if(nlong > 0 || nshort > 1 || nsigned + nunsigned > 1)
			error(sp->pos, "short with other words of a type");
		sp->type = nunsigned ? &tyushort : &tyshort;
	}else if(nlong){
		if(nlong > 2 || nsigned + nunsigned > 1)
			error(sp->pos, "too many words for a long");
		sp->type = nunsigned ? &tyulong : &tylong;
	}else if(nint || nsigned || nunsigned){
		if(nint > 1 || nsigned + nunsigned > 1)
			error(sp->pos, "too many words for an int");
		sp->type = nunsigned ? &tyuint : &tyint;
	}else if(any)
		sp->type = &tyint;	/* static x; const n = 4; as C has it */
	return any;
}

/* a parameter list, after its ( */
static Type*
params(Type *result)
{
	Param *first, **last, *p;
	Spec sp;
	char *name;
	Pos pos;
	Type *t;
	int variadic;

	first = nil;
	last = &first;
	variadic = 0;
	if(tok.kind == Kvoid && peek().kind == Trparen){
		next();
		next();
		return functype(result, nil, 0, 0);
	}
	while(tok.kind != Trparen){
		if(got(Tellipsis)){
			variadic = 1;
			break;
		}
		pos = tok.pos;
		if(!specifiers(&sp))
			syntax(tok.pos, "a parameter's type expected, not %s", tokname(tok.kind));
		name = nil;
		t = declarator(sp.type, &name, &pos, nil);
		if(t->kind == Tyarray)
			t = ptrto(t->base);
		else if(t->kind == Tyfunc)
			t = ptrto(t);
		else if(t->kind == Tyvoid)
			error(pos, "a parameter can't be void");
		p = emalloc(sizeof *p);
		p->name = name;
		p->type = t;
		p->pos = pos;
		*last = p;
		last = &p->next;
		if(!got(Tcomma))
			break;
	}
	expect(Trparen, "to end the parameters");
	return functype(result, first, variadic, 0);
}

/* what follows a declarator's name: ( ) and [ ] */
static Type*
suffixes(Type *t, Param **pp)
{
	vlong n;
	Type *f;
	Pos p;

	if(got(Tlparen)){
		f = params(nil);
		if(pp != nil)
			*pp = f->params;
		t = suffixes(t, nil);
		if(t->kind == Tyarray)
			error(tok.pos, "a function can't return an array");
		if(t->kind == Tyfunc)
			error(tok.pos, "a function can't return a function");
		f->base = t;
		return f;
	}
	if(got(Tlbrack)){
		n = -1;
		p = tok.pos;
		if(tok.kind != Trbrack){
			n = intconst();
			if(n < 0)
				error(p, "an array of %lld elements", n);
		}
		expect(Trbrack, "to end an array's length");
		t = suffixes(t, nil);
		if(t->kind == Tyfunc)
			error(p, "an array of functions");
		else if(!t->complete && t->kind != Tyarray)
			error(p, "an array of %s, whose size isn't known", typestr(t));
		return arrayof(t, n);
	}
	return t;
}

/* is the ( here a declarator's own, (*p) or (name), rather than parameters? */
static int
nested(void)
{
	Tok t;
	Sym *s;

	t = peek();
	if(t.kind == Tstar || t.kind == Tlparen || t.kind == Tlbrack)
		return t.kind != Tlbrack;
	if(t.kind == Tname){
		s = lookup(t.s);
		return s == nil || s->kind != Stypedef;
	}
	return 0;
}

/*
 * a declarator: *s, a name (or none, in a type name), (...) around one, and
 * suffixes. pp gets a function's parameters when the name is followed by
 * its parameter list, for a definition.
 */
static Type*
declarator(Type *t, char **name, Pos *pos, Param **pp)
{
	Type *hole, *inner;

	while(got(Tstar)){
		t = ptrto(t);
		while(tok.kind == Kconst || tok.kind == Kattribute){
			if(tok.kind == Kattribute)
				attributes();
			else
				next();
		}
	}
	if(tok.kind == Tlparen && nested()){
		next();
		hole = newtype(Tyvoid);
		inner = declarator(hole, name, pos, nil);
		expect(Trparen, "to end a declarator");
		t = suffixes(t, nil);
		*hole = *t;
		return inner;
	}
	if(tok.kind == Tname){
		if(name == nil)
			syntax(tok.pos, "a name where a type was expected");
		*name = tok.s;
		*pos = tok.pos;
		next();
	}
	t = suffixes(t, pp);
	attributes();
	return t;
}

/* a type alone, as a cast or sizeof has one */
Type*
typename(void)
{
	Spec sp;
	Pos pos;

	specifiers(&sp);
	return declarator(sp.type, nil, &pos, nil);
}

static void
funcdef(Sym *s, Spec *sp, Param *ps, Pos pos)
{
	if(s->defined)
		error(pos, "%s is defined twice", s->name);
	s->defined = 1;
	s->isnaked = sp->naked;
	if(sp->naked)
		nakedfunc(s, ps, pos);
	else
		funcbody(s, ps);
}

static Type*
emberword(int kind)
{
	switch(kind){
	case Kuint: return &tyuint;
	case Kushort: return &tyushort;
	case Kbyte: return &tybyte;
	case Ksbyte: return &tysbyte;
	case Kulong: return &tyulong;
	}
	return nil;
}

/* static T x: data of its own, under a name of its own */
static void
staticvar(Sym *s, Type **tp, int init)
{
	Init *list;

	list = nil;
	if(init)
		list = initializer(tp);
	s->type = *tp;
	if(!s->type->complete){
		error(s->pos, "%s is %s, whose size isn't known", s->name, typestr(s->type));
		return;
	}
	s->defined = 1;
	staticinit(s, s->type, list);
}

/* one declarator's worth of a declaration, after its declarator; 1 if it was a function's definition */
static int
declared(Spec *sp, char *name, Type *t, Param *ps, Pos pos)
{
	Sym *s, *old;
	Node *n;
	Init *list;

	if(sp->istypedef){
		declare(name, Stypedef, Snone, t, pos);
		return 0;
	}
	if(t->kind == Tyfunc){
		s = declare(name, Sfunc, sp->storage == Sstatic ? Sstatic : Sextern, t, pos);
		if(tok.kind == Tlbrace){
			if(level > 0)
				syntax(pos, "a function defined inside a function");
			funcdef(s, sp, ps, pos);
			return 1;
		}
		if(sp->naked)
			error(pos, "naked on a declaration, not a definition");
		return 0;
	}
	if(t->kind == Tyvoid){
		error(pos, "%s can't be void", name);
		return 0;
	}
	/* const int N = 4: a name for the number */
	if(sp->isconst && isint(t) && tok.kind == Tassign){
		next();
		n = condexpr();
		if(n->op == Onum){
			s = declare(name, Sconst, Snone, t, pos);
			s->value = convert(n, t, pos)->v;
			return 0;
		}
		if(level == 0 || sp->storage == Sstatic){
			error(n->pos, "a constant expected");
			return 0;
		}
		s = declare(name, Svar, Sauto, t, pos);
		s->addr = slot(t);
		genstore(s->addr, genexpr(convert(n, t, pos)), t);
		return 0;
	}
	if(level == 0){
		old = lookup(name);
		s = declare(name, Svar, sp->storage == Sstatic ? Sstatic : Sextern, t, pos);
		if(old == s && t->kind == Tyarray && t->n >= 0)
			s->type = t;
		if(got(Tassign)){
			if(sp->storage == Sextern)
				error(pos, "an extern given a value");
			if(s->defined)
				error(pos, "%s is defined twice", name);
			staticvar(s, &t, 1);
		}else if(sp->storage != Sextern)
			s->tentative = 1;
		return 0;
	}
	if(sp->storage == Sextern){
		declare(name, Svar, Sextern, t, pos);
		return 0;
	}
	if(sp->storage == Sstatic){
		s = declare(name, Svar, Sstatic, t, pos);
		s->asmname = smprint("%s.%d", name, ++nstatics);
		staticvar(s, &t, got(Tassign));
		return 0;
	}
	list = nil;
	if(got(Tassign))
		list = initializer(&t);
	if(!t->complete){
		error(pos, "%s is %s, whose size isn't known", name, typestr(t));
		return 0;
	}
	s = declare(name, Svar, Sauto, t, pos);
	s->addr = slot(t);
	if(list != nil || t->kind == Tyarray || isagg(t))
		if(list != nil)
			localinit(s->addr, t, list);
	return 0;
}

/* a declaration, at the top of the file or in a function, or a function's definition */
static void
declaration(void)
{
	Spec sp;
	char *name;
	Pos pos;
	Param *ps;
	Type *t, *e;

	if(tok.kind == Kstaticassert){
		staticassert();
		return;
	}
	if(!specifiers(&sp)){
		if(tok.kind == Tname && (peek().kind == Tname || peek().kind == Tstar))
			syntax(tok.pos, "%s isn't a type", tok.s);
		syntax(tok.pos, "a declaration expected, not %s", tokname(tok.kind));
	}
	if(got(Tsemi))
		return;
	for(;;){
		name = nil;
		ps = nil;
		pos = tok.pos;
		if(sp.istypedef && (e = emberword(tok.kind)) != nil){
			if(!sametype(e, sp.type))
				error(pos, "%s is Ember's own type, not %s", tokname(tok.kind), typestr(sp.type));
			next();
		}else{
			t = declarator(sp.type, &name, &pos, &ps);
			if(name == nil)
				syntax(pos, "a declaration without a name");
			if(declared(&sp, name, t, ps, pos))
				return;
		}
		if(!got(Tcomma))
			break;
	}
	expect(Tsemi, "after a declaration");
}

void
localdecl(void)
{
	declaration();
}

static void
external(void)
{
	if(got(Tsemi))
		return;
	if(tok.kind == Kasm){
		toplevelasm();
		return;
	}
	declaration();
}

/* skip to where the next declaration may start */
static void
skipdecl(void)
{
	int depth;

	depth = 0;
	for(; tok.kind != Teof; next()){
		if(tok.kind == Tlbrace)
			depth++;
		else if(tok.kind == Trbrace){
			if(--depth <= 0){
				next();
				return;
			}
		}else if(tok.kind == Tsemi && depth == 0){
			next();
			return;
		}
	}
}

void
program(void)
{
	jmp_buf here, *old;
	Sym *s;

	old = recover;
	recover = &here;
	while(tok.kind != Teof){
		if(setjmp(here)){
			while(level > 0)
				popscope();
			skipdecl();
			continue;
		}
		external();
	}
	recover = old;
	for(s = globals; s != nil; s = s->nextglobal)
		if(s->tentative && !s->defined){
			s->defined = 1;
			if(!s->type->complete)
				error(s->pos, "%s is %s, whose size isn't known", s->name, typestr(s->type));
			else
				staticinit(s, s->type, nil);
		}
}

/* recovery inside a function: statements set their own */
jmp_buf*
setrecover(jmp_buf *j)
{
	jmp_buf *old;

	old = recover;
	recover = j;
	return old;
}

static char*
readall(char *file, usize *np)
{
	char *buf;
	usize n, cap;
	long m;
	int fd;

	fd = open(file, OREAD);
	if(fd < 0){
		fprint(2, "ec: can't open %s: %r\n", file);
		exits("open");
	}
	cap = 65536;
	buf = emalloc(cap);
	n = 0;
	while((m = read(fd, buf+n, cap-n)) > 0){
		n += m;
		if(n == cap){
			cap *= 2;
			buf = realloc(buf, cap);
			if(buf == nil){
				fprint(2, "ec: out of memory\n");
				exits("memory");
			}
		}
	}
	close(fd);
	*np = n;
	return buf;
}

/* a new file: no names but the built-ins */
static void
declinit(void)
{
	Sym *s;
	Pos p;
	int i;
	static char *builtins[] = {"min", "max", "abs"};

	memset(names, 0, sizeof names);
	memset(tags, 0, sizeof tags);
	globals = nil;
	level = 0;
	p.file = "ec";
	p.line = 0;
	for(i = 0; i < (int)nelem(builtins); i++){
		s = newsym(builtins[i], Sbuiltin, Snone, &tyint, p);
		s->value = i;
	}
}

/* compile one file: what cpp made of it into QBE's language; the number of errors */
int
compile(char *file, char *in, char *ilout, char *extra)
{
	char *text;
	usize n;

	text = readall(in, &n);
	if(strcmp(ilout, "-") == 0)
		out = Bfdopen(1, OWRITE);
	else
		out = Bopen(ilout, OWRITE);
	if(out == nil){
		fprint(2, "ec: can't create %s: %r\n", ilout);
		exits("create");
	}
	declinit();
	typeinit();
	asminit();
	lexinit(file, text, n);
	program();
	flushdata();
	if(nerrors == 0 && extra != nil)
		writeasm(extra);
	if(strcmp(ilout, "-") == 0)
		Bflush(out);
	else
		Bterm(out);
	out = nil;
	return nerrors;
}
