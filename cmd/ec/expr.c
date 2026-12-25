/*
 * expr.c: expressions (docs/ember.md, "Expressions and statements"),
 * parsed into trees with C's precedence, each node typed as it's made,
 * with C's conversions, and constants worked out at once.
 */
#include <u.h>
#include <libc.h>
#include <bio.h>
#include "ec.h"

static Node *unary(void);
static Node *castexpr(void);
static Node *addrof(Node*, Pos);
static Node *member(Node*, int, Pos);
static Node *offsetofexpr(Pos);
static Node *cast(Node*, Type*);
static Node *vabuiltin(Pos);

Node*
mknode(int op, Type *t, Pos p)
{
	Node *n;

	n = emalloc(sizeof *n);
	n->op = op;
	n->type = t;
	n->pos = p;
	return n;
}

/* a constant cut to its type's width, and its sign */
static uvlong
fit(uvlong v, Type *t)
{
	if(t->kind == Typtr)
		return v;
	switch(t->size){
	case 1:
		return issigned(t) ? (uvlong)(vlong)(s8)v : (u8)v;
	case 2:
		return issigned(t) ? (uvlong)(vlong)(s16)v : (u16)v;
	case 4:
		return issigned(t) ? (uvlong)(vlong)(s32)v : (u32)v;
	}
	return v;
}

Node*
mknum(uvlong v, Type *t, Pos p)
{
	Node *n;

	n = mknode(Onum, t, p);
	n->v = fit(v, t);
	return n;
}

int
islvalue(Node *n)
{
	return n->op == Ovar || n->op == Oderef || n->op == Ofield;
}

/* an array's value is its address, a function's too */
Node*
rvalue(Node *n)
{
	Node *a;

	if(n->type->kind == Tyarray){
		if(n->op == Oderef)
			return cast(n->l, ptrto(n->type->base));
		a = mknode(Oaddr, ptrto(n->type->base), n->pos);
		a->l = n;
		return a;
	}
	if(n->type->kind == Tyfunc){
		a = mknode(Oaddr, ptrto(n->type), n->pos);
		a->l = n;
		return a;
	}
	return n;
}

static Node*
cast(Node *n, Type *t)
{
	Node *c;

	if(sametype(n->type, t))
		return n;
	if(n->op == Onum && isscalar(t))
		return mknum(n->v, t, n->pos);
	c = mknode(Ocast, t, n->pos);
	c->l = n;
	return c;
}

static int
isnull(Node *n)
{
	return n->op == Onum && n->v == 0 && isint(n->type);
}

/* n as a value of t, where Ember converts without being asked; an error if it doesn't */
Node*
convert(Node *n, Type *t, Pos p)
{
	Type *f;

	n = rvalue(n);
	f = n->type;
	if(sametype(f, t))
		return n;
	if(isint(f) && isint(t))
		return cast(n, t);
	if((f->kind == Typtr && isint(t)) || (isint(f) && t->kind == Typtr)){
		/* an address is 64 bits: a narrower integer holds one only when asked to (a constant is what it says) */
		if((isint(t) && t->size < 8) || (isint(f) && f->size < 8 && n->op != Onum))
			error(p, "%s is not %s: a cast is needed", typestr(f), typestr(t));
		return cast(n, t);
	}
	if(f->kind == Typtr && t->kind == Typtr){
		if(f->base->kind == Tyvoid || t->base->kind == Tyvoid || sametype(f->base, t->base))
			return cast(n, t);
		error(p, "%s is not %s: a cast is needed", typestr(f), typestr(t));
		return cast(n, t);
	}
	if(t->kind == Tyvoid)
		return cast(n, t);
	error(p, "%s can't become %s", typestr(f), typestr(t));
	return mknum(0, isscalar(t) ? t : &tyint, p);
}

/* bytes and shorts become ints */
static Type*
promote(Type *t)
{
	if(isint(t) && t->size < 4)
		return &tyint;
	return t;
}

/* C's usual arithmetic conversions, for LP64 */
static Type*
usual(Type *a, Type *b)
{
	a = promote(a);
	b = promote(b);
	if(a->kind == Tyulong || b->kind == Tyulong)
		return &tyulong;
	if(a->kind == Tylong || b->kind == Tylong)
		return &tylong;
	if(a->kind == Tyuint || b->kind == Tyuint)
		return &tyuint;
	return &tyint;
}

static int
needint(Node *n, char *what)
{
	if(!isint(n->type)){
		error(n->pos, "%s wants an integer, not %s", what, typestr(n->type));
		return 0;
	}
	return 1;
}

static int
needscalar(Node *n, char *what)
{
	if(!isscalar(n->type)){
		error(n->pos, "%s wants a number or a pointer, not %s", what, typestr(n->type));
		return 0;
	}
	return 1;
}

/* a binary operation on two constants of type t (the operands' type, for a comparison) */
static int
foldop(int op, uvlong a, uvlong b, Type *t, uvlong *v, Pos p)
{
	int s, w;

	s = issigned(t);
	w = t->size == 8 || t->kind == Typtr;
	switch(op){
	case Oadd: *v = a + b; break;
	case Osub: *v = a - b; break;
	case Omul: *v = a * b; break;
	case Odiv:
	case Omod:
		if(b == 0){
			error(p, "a constant divided by zero");
			*v = 0;
			break;
		}
		/* the most negative number by -1 overflows C's division: give what AArch64's divide gives
		 * (x86's traps), the wrapped quotient and a remainder of 0 */
		if(s && w && (vlong)b == -1)
			*v = op == Odiv ? 0 - a : 0;
		else if(s && !w && (s32)b == -1)
			*v = op == Odiv ? (uvlong)(vlong)(s32)(0u - (u32)a) : 0;
		else if(s && w)
			*v = op == Odiv ? (uvlong)((vlong)a / (vlong)b) : (uvlong)((vlong)a % (vlong)b);
		else if(s)
			*v = op == Odiv ? (uvlong)(vlong)((s32)a / (s32)b) : (uvlong)(vlong)((s32)a % (s32)b);
		else if(w)
			*v = op == Odiv ? a / b : a % b;
		else
			*v = op == Odiv ? (u32)a / (u32)b : (u32)a % (u32)b;
		break;
	case Oshl: *v = a << (b & (w ? 63 : 31)); break;
	case Oshr:
		b &= w ? 63 : 31;
		if(s && w)
			*v = (uvlong)((vlong)a >> b);
		else if(s)
			*v = (uvlong)(vlong)((s32)a >> b);
		else
			*v = w ? a >> b : (u32)a >> b;
		break;
	case Oand: *v = a & b; break;
	case Oor: *v = a | b; break;
	case Oxor: *v = a ^ b; break;
	case Oeq: *v = a == b; break;
	case One: *v = a != b; break;
	case Olt: *v = s ? (vlong)a < (vlong)b : a < b; break;
	case Ole: *v = s ? (vlong)a <= (vlong)b : a <= b; break;
	case Ogt: *v = s ? (vlong)a > (vlong)b : a > b; break;
	case Oge: *v = s ? (vlong)a >= (vlong)b : a >= b; break;
	default:
		return 0;
	}
	return 1;
}

static Node*
bin(int op, Type *t, Node *l, Node *r, Pos p)
{
	Node *n;
	uvlong v;

	if(l->op == Onum && r->op == Onum && isscalar(l->type) && foldop(op, l->v, r->v, l->type, &v, p))
		return mknum(v, t, p);
	n = mknode(op, t, p);
	n->l = l;
	n->r = r;
	n->ot = l->type;
	return n;
}

/* a pointer moved by n elements: n made a long and scaled */
static Node*
scaled(Node *n, Type *ptr, Pos p)
{
	vlong size;

	size = ptr->base->size;
	if(ptr->base->kind == Tyvoid)
		size = 1;
	else if(!ptr->base->complete)
		error(p, "arithmetic on %s, whose size isn't known", typestr(ptr));
	n = cast(n, &tylong);
	if(size == 1)
		return n;
	return bin(Omul, &tylong, n, mknum(size, &tylong, p), p);
}

static Node*
binary(int op, Node *l, Node *r, Pos p)
{
	Type *t, *lt, *rt;
	Node *n;

	l = rvalue(l);
	r = rvalue(r);
	lt = l->type;
	rt = r->type;
	switch(op){
	case Oadd:
		if(lt->kind == Typtr && isint(rt))
			return bin(Oadd, lt, l, scaled(r, lt, p), p);
		if(isint(lt) && rt->kind == Typtr)
			return bin(Oadd, rt, r, scaled(l, rt, p), p);
		break;
	case Osub:
		if(lt->kind == Typtr && isint(rt))
			return bin(Osub, lt, l, scaled(r, lt, p), p);
		if(lt->kind == Typtr && rt->kind == Typtr){
			if(!sametype(lt->base, rt->base))
				error(p, "subtracting %s from %s", typestr(rt), typestr(lt));
			n = bin(Osub, &tylong, cast(l, &tylong), cast(r, &tylong), p);
			if(lt->base->size > 1)
				n = bin(Odiv, &tylong, n, mknum(lt->base->size, &tylong, p), p);
			return n;
		}
		break;
	case Oeq: case One: case Olt: case Ole: case Ogt: case Oge:
		if(lt->kind == Typtr || rt->kind == Typtr){
			if(lt->kind == Typtr && rt->kind == Typtr){
				if(!sametype(lt->base, rt->base) && lt->base->kind != Tyvoid && rt->base->kind != Tyvoid)
					error(p, "comparing %s with %s", typestr(lt), typestr(rt));
			}else if(!isint(lt) || !isint(rt)){
				if(!isscalar(lt) || !isscalar(rt))
					error(p, "comparing %s with %s", typestr(lt), typestr(rt));
			}
			return bin(op, &tyint, cast(l, &tyulong), cast(r, &tyulong), p);
		}
		if(!needint(l, "a comparison") || !needint(r, "a comparison"))
			return mknum(0, &tyint, p);
		t = usual(lt, rt);
		return bin(op, &tyint, cast(l, t), cast(r, t), p);
	case Oshl: case Oshr:
		if(!needint(l, "a shift") || !needint(r, "a shift"))
			return mknum(0, &tyint, p);
		t = promote(lt);
		return bin(op, t, cast(l, t), cast(r, &tyint), p);
	}
	if(!needint(l, "arithmetic") || !needint(r, "arithmetic"))
		return mknum(0, &tyint, p);
	t = usual(lt, rt);
	return bin(op, t, cast(l, t), cast(r, t), p);
}

/* a value as true or false: an int, 1 or 0 */
static Node*
logical(int op, Node *l, Node *r, Pos p)
{
	Node *n;

	l = rvalue(l);
	r = rvalue(r);
	needscalar(l, op == Oandand ? "&&" : "||");
	needscalar(r, op == Oandand ? "&&" : "||");
	if(l->op == Onum && r->op == Onum){
		if(op == Oandand)
			return mknum(l->v != 0 && r->v != 0, &tyint, p);
		return mknum(l->v != 0 || r->v != 0, &tyint, p);
	}
	n = mknode(op, &tyint, p);
	n->l = l;
	n->r = r;
	return n;
}

static Node*
cond(Node *c, Node *a, Node *b, Pos p)
{
	Node *n;
	Type *t;

	c = rvalue(c);
	a = rvalue(a);
	b = rvalue(b);
	needscalar(c, "?:");
	if(isint(a->type) && isint(b->type)){
		t = usual(a->type, b->type);
		a = cast(a, t);
		b = cast(b, t);
	}else if(a->type->kind == Typtr && (b->type->kind == Typtr || isnull(b))){
		t = a->type;
		if(b->type->kind == Typtr && a->type->base->kind == Tyvoid)
			t = b->type;
		b = cast(b, t);
		a = cast(a, t);
	}else if(b->type->kind == Typtr && isnull(a)){
		t = b->type;
		a = cast(a, t);
	}else if(a->type->kind == Tyvoid && b->type->kind == Tyvoid)
		t = &tyvoid;
	else{
		if(isagg(a->type) || isagg(b->type))
			error(p, "a struct's value from ?: is not in Ember");
		else
			error(p, "?: of %s and %s", typestr(a->type), typestr(b->type));
		return a;
	}
	if(c->op == Onum && a->op == Onum && b->op == Onum)
		return c->v ? a : b;
	n = mknode(Ocond, t, p);
	n->l = c;
	n->r = a;
	n->x = b;
	return n;
}

static Node*
call(Node *f, Pos p)
{
	Node *n, *a, **args;
	Type *ft;
	Param *pr;
	int nargs, cap;

	f = rvalue(f);
	ft = f->type;
	if(ft->kind == Typtr && ft->base->kind == Tyfunc)
		ft = ft->base;
	else{
		error(p, "a call of %s, which isn't a function", typestr(f->type));
		ft = functype(&tyint, nil, 1, 0);
	}
	args = nil;
	nargs = cap = 0;
	pr = ft->params;
	if(tok.kind != Trparen){
		for(;;){
			a = assignexpr();
			if(pr != nil){
				a = convert(a, pr->type, a->pos);
				pr = pr->next;
			}else if(ft->variadic){
				a = rvalue(a);
				if(isagg(a->type))
					error(a->pos, "a struct can't be passed to ...");
				else if(isint(a->type))
					a = cast(a, promote(a->type));
			}else{
				error(a->pos, "too many arguments to a function taking %d", nargs);
				a = rvalue(a);
			}
			if(nargs == cap){
				cap = cap ? cap*2 : 8;
				args = realloc(args, cap * sizeof *args);
			}
			args[nargs++] = a;
			if(!got(Tcomma))
				break;
		}
	}
	expect(Trparen, "to end a call's arguments");
	if(pr != nil)
		error(p, "too few arguments to a function");
	n = mknode(Ocall, ft->base, p);
	n->l = f;
	n->args = args;
	n->nargs = nargs;
	n->ftype = ft;
	return n;
}

/* min, max, abs: on integers by the usual conversions */
static Node*
builtin(Sym *s, Pos p)
{
	Node *a, *b, *n;
	Type *t;
	uvlong v;

	expect(Tlparen, nil);
	a = rvalue(assignexpr());
	needint(a, s->name);
	b = nil;
	if(s->value != 2){
		expect(Tcomma, nil);
		b = rvalue(assignexpr());
		needint(b, s->name);
		t = usual(a->type, b->type);
		b = cast(b, t);
	}else
		t = promote(a->type);
	a = cast(a, t);
	expect(Trparen, nil);
	if(a->op == Onum && (b == nil || b->op == Onum)){
		if(s->value == 2){
			v = issigned(t) && (vlong)fit(a->v, t) < 0 ? -a->v : a->v;
			return mknum(v, t, p);
		}
		foldop(Olt, a->v, b->v, t, &v, p);
		if(s->value == 0)
			return v ? a : b;
		return v ? b : a;
	}
	n = mknode(Obuiltin, t, p);
	n->sub = s->value;
	n->l = a;
	n->r = b;
	n->ot = t;
	return n;
}

static int nstrings;

static Node*
primary(void)
{
	Node *n;
	Sym *s;
	Buf b;
	Pos p;

	p = tok.pos;
	switch(tok.kind){
	case Tnum:
		n = mknum(tok.v, tok.type, p);
		next();
		return n;
	case Tstr:
		memset(&b, 0, sizeof b);
		while(tok.kind == Tstr){
			bwrite(&b, tok.s, tok.len);
			next();
		}
		n = mknode(Ostr, arrayof(&tybyte, b.n + 1), p);
		n->sym = emalloc(sizeof *n->sym);
		n->sym->asmname = genstr(b.s != nil ? b.s : "", b.n);
		n->sym->strbytes = b.s != nil ? b.s : estrdup("");
		n->sym->kind = Svar;
		n->sym->storage = Sstatic;
		n->v = nstrings++;
		return n;
	case Tname:
		if(strcmp(tok.s, "__builtin_offsetof") == 0){
			next();
			return offsetofexpr(p);
		}
		if(strncmp(tok.s, "__builtin_va_", 13) == 0 && lookup(tok.s) == nil)
			return vabuiltin(p);
		s = lookup(tok.s);
		if(s == nil){
			error(p, "%s isn't declared", tok.s);
			next();
			if(tok.kind == Tlparen){
				next();
				while(tok.kind != Trparen && tok.kind != Teof && tok.kind != Tsemi)
					next();
				got(Trparen);
			}
			return mknum(0, &tyint, p);
		}
		next();
		if(s->kind == Sconst)
			return mknum(s->value, s->type, p);
		if(s->kind == Sbuiltin)
			return builtin(s, p);
		if(s->kind == Stypedef)
			syntax(p, "%s is a type, not a value", s->name);
		n = mknode(Ovar, s->type, p);
		n->sym = s;
		return n;
	case Tlparen:
		next();
		n = expr();
		expect(Trparen, "to end what ( began");
		return n;
	case Kasm:
		syntax(p, "asm is only in a naked function, or outside functions");
	}
	syntax(p, "an expression expected, not %s", tokname(tok.kind));
	return nil;
}

static Node*
deref(Node *n, Pos p)
{
	Node *d;

	n = rvalue(n);
	if(n->type->kind != Typtr){
		error(p, "* of %s, which is not a pointer", typestr(n->type));
		return mknum(0, &tyint, p);
	}
	if(n->type->base->kind == Tyvoid){
		error(p, "* of a void *");
		return mknum(0, &tyint, p);
	}
	if(n->op == Oaddr)
		return n->l;
	d = mknode(Oderef, n->type->base, p);
	d->l = n;
	return d;
}

static Node*
incdec(int op, Node *l, int up, Pos p)
{
	Node *n;
	vlong d;

	if(!islvalue(l)){
		error(p, "%s of what isn't a variable", up > 0 ? "++" : "--");
		return l;
	}
	if(!needscalar(l, up > 0 ? "++" : "--"))
		return l;
	d = up;
	if(l->type->kind == Typtr){
		if(!l->type->base->complete && l->type->base->kind != Tyvoid)
			error(p, "arithmetic on %s, whose size isn't known", typestr(l->type));
		d *= l->type->base->kind == Tyvoid ? 1 : l->type->base->size;
	}
	n = mknode(op, l->type, p);
	n->l = l;
	n->v = d;
	return n;
}

static Node*
postfix(void)
{
	Node *n, *i;
	Pos p;

	n = primary();
	for(;;){
		p = tok.pos;
		if(got(Tlparen))
			n = call(n, p);
		else if(got(Tlbrack)){
			i = expr();
			expect(Trbrack, "to end an index");
			n = deref(binary(Oadd, n, i, p), p);
		}else if(got(Tdot))
			n = member(n, 0, p);
		else if(got(Tarrow))
			n = member(n, 1, p);
		else if(got(Tinc))
			n = incdec(Opostinc, n, 1, p);
		else if(got(Tdec))
			n = incdec(Opostinc, n, -1, p);
		else
			return n;
	}
}

Field*
findfield(Type *t, char *name)
{
	Field *f;

	for(f = t->fields; f != nil; f = f->next)
		if(f->name != nil && strcmp(f->name, name) == 0)
			return f;
	return nil;
}

/* what a bit-field is read as: an int, unless it's a uint's 32 bits or a long's */
Type*
bittype(Field *f)
{
	if(f->type->size == 8)
		return f->type;
	if(!issigned(f->type) && f->bits == 32)
		return &tyuint;
	return &tyint;
}

/* a pointer to a struct that's a value, not a variable: a call's, say */
static Node*
aggaddr(Node *n, Pos p)
{
	Node *a;

	if(n->op == Ovar || n->op == Oderef)
		return addrof(n, p);
	a = mknode(Oaddr, ptrto(n->type), p);
	a->l = n;
	return a;
}

/* s.name, or p->name if ptr is p */
static Node*
member(Node *n, int arrow, Pos p)
{
	Type *t;
	Field *f;
	Node *a, *m;
	char *name;

	if(tok.kind != Tname)
		syntax(tok.pos, "a field's name expected after %s", arrow ? "->" : ".");
	name = tok.s;
	next();
	if(arrow){
		n = rvalue(n);
		if(n->type->kind != Typtr || !isagg(n->type->base)){
			error(p, "-> on %s, which isn't a pointer to a struct", typestr(n->type));
			return mknum(0, &tyint, p);
		}
		t = n->type->base;
	}else{
		if(!isagg(n->type)){
			error(p, ".%s of %s, which isn't a struct", name, typestr(n->type));
			return mknum(0, &tyint, p);
		}
		t = n->type;
		n = aggaddr(n, p);
	}
	if(!t->complete){
		error(p, "%s, whose fields aren't known", typestr(t));
		return mknum(0, &tyint, p);
	}
	f = findfield(t, name);
	if(f == nil){
		error(p, "%s has no field %s", typestr(t), name);
		return mknum(0, &tyint, p);
	}
	a = cast(binary(Oadd, cast(n, &tyulong), mknum(f->off, &tyulong, p), p), ptrto(f->type));
	if(f->bitfield){
		m = mknode(Ofield, bittype(f), p);
		m->l = a;
		m->field = f;
		return m;
	}
	return deref(a, p);
}

/* __builtin_offsetof(type, field.field[i]...): where that is in a type, as &((type*)0)->field */
static Node*
offsetofexpr(Pos p)
{
	Type *t;
	Node *n;

	expect(Tlparen, "after __builtin_offsetof");
	t = typename();
	expect(Tcomma, "after offsetof's type");
	n = member(cast(mknum(0, &tyulong, p), ptrto(t)), 1, p);
	for(;;){
		if(got(Tdot))
			n = member(n, 0, p);
		else if(got(Tlbrack)){
			n = deref(binary(Oadd, n, expr(), p), p);
			expect(Trbrack, "to end an index");
		}else
			break;
	}
	expect(Trparen, "to end offsetof");
	n = cast(addrof(n, p), &tyulong);
	if(n->op != Onum)
		error(p, "offsetof of what isn't a field at a constant place");
	return n;
}

/*
 * __builtin_va_start(ap, last), __builtin_va_arg(ap, type),
 * __builtin_va_end(ap): u.h's va_start, va_arg and va_end. ap is an
 * array on x86-64 and a struct on AArch64 (valisttype), or a pointer
 * where it's a parameter; whichever, its value is the va_list's address.
 */
static Node*
vabuiltin(Pos p)
{
	char *name;
	Node *n, *ap;
	Type *t;

	name = tok.s + 13;
	next();
	expect(Tlparen, "after a va_ builtin");
	ap = rvalue(assignexpr());
	if(ap->type->kind != Typtr && !sametype(ap->type, valisttype()))
		error(p, "va_%s of %s, which isn't a va_list", name, typestr(ap->type));
	if(strcmp(name, "start") == 0){
		expect(Tcomma, "after va_start's va_list");
		assignexpr();
		if(curfn == nil || !curfn->type->variadic)
			error(p, "va_start in a function without ...");
		n = mknode(Ovastart, &tyvoid, p);
	}else if(strcmp(name, "arg") == 0){
		expect(Tcomma, "after va_arg's va_list");
		t = typename();
		if(!isscalar(t)){
			error(p, "va_arg of %s: only integers and pointers are passed to ...", typestr(t));
			t = &tyint;
		}
		n = mknode(Ovaarg, t, p);
	}else if(strcmp(name, "end") == 0)
		n = mknode(Ovaend, &tyvoid, p);
	else{
		error(p, "__builtin_va_%s isn't Ember's", name);
		n = mknode(Ovaend, &tyvoid, p);
	}
	expect(Trparen, "to end a va_ builtin");
	n->l = ap;
	return n;
}

static int
startstype(Tok t)
{
	Sym *s;

	switch(t.kind){
	case Kint: case Kuint: case Kshort: case Kushort: case Kbyte: case Ksbyte: case Kchar:
	case Klong: case Kulong: case Kvoid: case Ksigned: case Kunsigned: case Kstruct: case Kunion:
	case Kenum: case Kconst: case Kvalist:
		return 1;
	case Tname:
		s = lookup(t.s);
		return s != nil && s->kind == Stypedef;
	}
	return 0;
}

static Node*
sizeofexpr(Pos p)
{
	Type *t;
	Node *n;

	if(tok.kind == Tlparen && startstype(peek())){
		next();
		t = typename();
		expect(Trparen, "to end sizeof's type");
	}else{
		n = unary();
		t = n->type;
		if(n->op == Ofield){
			error(p, "sizeof a bit-field");
			return mknum(4, &tyulong, p);
		}
	}
	if(t->kind == Tyfunc || !t->complete)
		error(p, "sizeof %s, whose size isn't known", typestr(t));
	return mknum(t->size, &tyulong, p);
}

static Node*
addrof(Node *n, Pos p)
{
	Node *a;

	if(n->op == Ofield){
		error(p, "a bit-field has no address");
		return n;
	}
	if(n->op != Ovar && n->op != Oderef && n->op != Ostr){
		error(p, "& of what has no address");
		return n;
	}
	if(n->op == Oderef)
		return cast(n->l, ptrto(n->type));
	a = mknode(Oaddr, ptrto(n->type), p);
	a->l = n;
	return a;
}

static Node*
unary(void)
{
	Node *n;
	Pos p;

	p = tok.pos;
	switch(tok.kind){
	case Tminus:
		next();
		n = rvalue(castexpr());
		if(!needint(n, "-"))
			return n;
		return binary(Osub, mknum(0, promote(n->type), p), n, p);
	case Tplus:
		next();
		n = rvalue(castexpr());
		if(!needint(n, "+"))
			return n;
		return cast(n, promote(n->type));
	case Ttilde:
		next();
		n = rvalue(castexpr());
		if(!needint(n, "~"))
			return n;
		return binary(Oxor, n, mknum(~0ULL, promote(n->type), p), p);
	case Tnot:
		next();
		n = rvalue(castexpr());
		needscalar(n, "!");
		if(n->type->kind == Typtr)
			return binary(Oeq, n, mknum(0, &tyulong, p), p);
		return binary(Oeq, n, mknum(0, &tyint, p), p);
	case Tstar:
		next();
		return deref(castexpr(), p);
	case Tamp:
		next();
		return addrof(castexpr(), p);
	case Tinc:
		next();
		return incdec(Opreinc, unary(), 1, p);
	case Tdec:
		next();
		return incdec(Opreinc, unary(), -1, p);
	case Ksizeof:
		next();
		return sizeofexpr(p);
	}
	return postfix();
}

static Node*
castexpr(void)
{
	Type *t;
	Node *n;
	Pos p;

	p = tok.pos;
	if(tok.kind == Tlparen && startstype(peek())){
		next();
		t = typename();
		expect(Trparen, "to end a cast");
		n = rvalue(castexpr());
		if(t->kind == Tyvoid)
			return cast(n, t);
		if(!isscalar(t)){
			error(p, "a cast to %s", typestr(t));
			return n;
		}
		if(!isscalar(n->type)){
			error(p, "a cast of %s", typestr(n->type));
			return mknum(0, t, p);
		}
		return cast(n, t);
	}
	return unary();
}

/* binary operators by precedence, loosest first */
static struct {
	int	tok;
	int	op;
	int	prec;
} binops[] = {
	{Toror, Ooror, 1},
	{Tandand, Oandand, 2},
	{Tbar, Oor, 3},
	{Tcaret, Oxor, 4},
	{Tamp, Oand, 5},
	{Teq, Oeq, 6}, {Tne, One, 6},
	{Tlt, Olt, 7}, {Tgt, Ogt, 7}, {Tle, Ole, 7}, {Tge, Oge, 7},
	{Tshl, Oshl, 8}, {Tshr, Oshr, 8},
	{Tplus, Oadd, 9}, {Tminus, Osub, 9},
	{Tstar, Omul, 10}, {Tslash, Odiv, 10}, {Tpercent, Omod, 10},
};

static int
binop(int kind, int *op)
{
	int i;

	for(i = 0; i < (int)nelem(binops); i++)
		if(binops[i].tok == kind){
			*op = binops[i].op;
			return binops[i].prec;
		}
	return -1;
}

static Node*
binexpr(int minprec)
{
	Node *l, *r;
	int op, prec;
	Pos p;

	l = castexpr();
	while((prec = binop(tok.kind, &op)) >= minprec){
		p = tok.pos;
		next();
		r = binexpr(prec + 1);
		if(op == Oandand || op == Ooror)
			l = logical(op, l, r, p);
		else
			l = binary(op, l, r, p);
	}
	return l;
}

Node*
condexpr(void)
{
	Node *c, *a, *b;
	Pos p;

	c = binexpr(1);
	p = tok.pos;
	if(!got(Tquest))
		return c;
	a = expr();
	expect(Tcolon, "in ?:");
	b = condexpr();
	return cond(c, a, b, p);
}

static Node*
assign(Node *l, Node *r, Pos p)
{
	Node *n;

	if(!islvalue(l)){
		error(p, "what's assigned to must be a variable, or what a pointer points to");
		return r;
	}
	if(l->type->kind == Tyarray || l->type->kind == Tyfunc){
		error(p, "%s can't be assigned to", typestr(l->type));
		return r;
	}
	n = mknode(Oassign, l->type, p);
	n->l = l;
	n->r = convert(r, l->type, p);
	return n;
}

static struct {
	int	tok;
	int	op;
} asgops[] = {
	{Taddeq, Oadd}, {Tsubeq, Osub}, {Tmuleq, Omul}, {Tdiveq, Odiv}, {Tmodeq, Omod},
	{Tandeq, Oand}, {Toreq, Oor}, {Txoreq, Oxor}, {Tshleq, Oshl}, {Tshreq, Oshr},
};

/* l op= r: l's address is worked out once; the operation is done in ot */
static Node*
asgop(int op, Node *l, Node *r, Pos p)
{
	Node *n;
	Type *t;

	r = rvalue(r);
	if(!islvalue(l)){
		error(p, "what's assigned to must be a variable, or what a pointer points to");
		return r;
	}
	if(l->type->kind == Typtr && (op == Oadd || op == Osub) && isint(r->type)){
		r = scaled(r, l->type, p);
		t = &tylong;
	}else{
		if(!needint(l, "an op=") || !needint(r, "an op="))
			return r;
		if(op == Oshl || op == Oshr){
			t = promote(l->type);
			r = cast(r, &tyint);
		}else{
			t = usual(l->type, r->type);
			r = cast(r, t);
		}
	}
	n = mknode(Oasgop, l->type, p);
	n->sub = op;
	n->l = l;
	n->r = r;
	n->ot = t;
	return n;
}

Node*
assignexpr(void)
{
	Node *l;
	Pos p;
	int i;

	l = condexpr();
	p = tok.pos;
	if(got(Tassign))
		return assign(l, assignexpr(), p);
	for(i = 0; i < (int)nelem(asgops); i++)
		if(tok.kind == asgops[i].tok){
			next();
			return asgop(asgops[i].op, l, assignexpr(), p);
		}
	return l;
}

Node*
expr(void)
{
	Node *l, *r, *n;
	Pos p;

	l = assignexpr();
	while(tok.kind == Tcomma){
		p = tok.pos;
		next();
		r = rvalue(assignexpr());
		n = mknode(Ocomma, r->type, p);
		n->l = l;
		n->r = r;
		l = n;
	}
	return l;
}

vlong
intconst(void)
{
	Node *n;

	n = condexpr();
	if(n->op != Onum || !isint(n->type)){
		error(n->pos, "a constant expected");
		return 0;
	}
	return n->v;
}
