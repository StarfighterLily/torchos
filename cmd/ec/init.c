/*
 * init.c: initializers (docs/ember.md, "Declarations"): what follows a
 * declaration's =, read into pieces at offsets within the object, as C
 * reads them (braces, or none where a struct or an array is filled from
 * the list it's in, and a string for a byte array). A global's or a
 * static's become QBE's data; a local's, stores after zeros.
 */
#include <u.h>
#include <libc.h>
#include <bio.h>
#include "ec.h"

static Init **last;
static Field *curbit;	/* the bit-field being given a value */
static Node *pending;	/* a value read for a struct, which is its first scalar's: C's braces left out */
static int nested;	/* within braces, where C's may be left out */

/* the next value in the list: the one read already, if there is one */
static Node*
value(void)
{
	Node *n;

	if(pending != nil){
		n = pending;
		pending = nil;
		return n;
	}
	return assignexpr();
}

static void
item(Type *t, vlong off, Node *n)
{
	Init *i;

	i = emalloc(sizeof *i);
	i->off = off;
	i->type = t;
	i->field = curbit;
	i->n = n;
	*last = i;
	last = &i->next;
}

static int
isbytes(Type *t)
{
	return t->kind == Tyarray && t->base->size == 1 && isint(t->base);
}

static vlong initsub(Type*, vlong);

/* the nth field to be given a value: a union's first only; bit-fields without names are skipped */
static Field*
nthfield(Type *t, int n)
{
	Field *f;

	for(f = t->fields; f != nil; f = f->next){
		if(f->name == nil)
			continue;
		if(n-- == 0)
			return f;
		if(t->kind == Tyunion)
			return nil;
	}
	return nil;
}

/* an array's elements or a struct's fields, braced or (braced 0) taken from the list around */
static vlong
initagg(Type *t, vlong off, int braced)
{
	vlong n, max;
	Field *f;
	Type *sub;
	vlong suboff;
	Pos p;

	n = max = 0;
	nested++;
	for(;;){
		if(tok.kind == Trbrace && pending == nil)
			break;
		p = tok.pos;
		if(t->kind == Tyarray){
			if(t->n >= 0 && n >= t->n){
				if(braced)
					syntax(p, "more values than %s holds", typestr(t));
				break;
			}
			sub = t->base;
			suboff = off + n*sub->size;
		}else{
			f = nthfield(t, n);
			if(f == nil){
				if(braced)
					syntax(p, "more values than %s has fields", typestr(t));
				break;
			}
			sub = f->type;
			suboff = off + f->off;
		}
		if(t->kind != Tyarray && f->bitfield){
			curbit = f;
			if(pending == nil && got(Tlbrace)){
				item(sub, suboff, convert(assignexpr(), sub, p));
				got(Tcomma);
				expect(Trbrace, "after a value in braces");
			}else
				item(sub, suboff, convert(value(), sub, p));
			curbit = nil;
		}else
			initsub(sub, suboff);
		n++;
		if(n > max)
			max = n;
		if(t->kind == Tyunion && !braced)
			break;
		if(braced){
			if(!got(Tcomma))
				break;
		}else{
			if(t->kind == Tyarray && t->n >= 0 && n >= t->n)
				break;
			if(t->kind != Tyarray && nthfield(t, n) == nil)
				break;
			if(tok.kind != Tcomma || peek().kind == Trbrace)
				break;
			next();
		}
	}
	nested--;
	return max;
}

/* one object's initializer: its elements, if it's an array */
static vlong
initsub(Type *t, vlong off)
{
	Node *n;
	vlong count;
	Pos p;

	p = tok.pos;
	if(pending != nil){
		if((isbytes(t) && pending->op == Ostr) || (isagg(t) && sametype(pending->type, t))){
			n = value();
			if(isbytes(t) && t->n >= 0 && n->type->n - 1 > t->n)
				error(p, "a string of %lld bytes for %s", n->type->n - 1, typestr(t));
			item(t, off, n);
			return isbytes(t) ? n->type->n : 1;
		}
		if(t->kind == Tyarray || isagg(t))
			return initagg(t, off, 0);
		item(t, off, convert(value(), t, p));
		return 1;
	}
	if(isbytes(t) && (tok.kind == Tstr || (tok.kind == Tlbrace && peek().kind == Tstr))){
		if(got(Tlbrace)){
			n = assignexpr();
			got(Tcomma);
			expect(Trbrace, nil);
		}else
			n = assignexpr();
		if(n->op != Ostr){
			error(p, "a string expected");
			return 0;
		}
		if(t->n >= 0 && n->type->n - 1 > t->n)
			error(p, "a string of %lld bytes for %s", n->type->n - 1, typestr(t));
		item(t, off, n);
		return n->type->n;
	}
	if(got(Tlbrace)){
		if(isscalar(t)){
			n = convert(assignexpr(), t, p);
			item(t, off, n);
			got(Tcomma);
			expect(Trbrace, "after a value in braces");
			return 1;
		}
		if(t->kind != Tyarray && !isagg(t))
			syntax(p, "%s can't be given a value", typestr(t));
		count = initagg(t, off, 1);
		expect(Trbrace, "to end the values");
		return count;
	}
	if(t->kind == Tyarray || isagg(t)){
		if(isagg(t) && tok.kind != Tlbrace){
			/* a struct from another of its type, or filled from the list, the value read its first */
			n = assignexpr();
			if(isagg(n->type) && sametype(n->type, t)){
				item(t, off, n);
				return 1;
			}
			if(isagg(n->type) || !nested)
				syntax(p, "%s given %s", typestr(t), typestr(n->type));
			pending = n;
		}else if(!nested)
			syntax(p, "an array's values must be in braces");
		return initagg(t, off, 0);
	}
	n = convert(assignexpr(), t, p);
	item(t, off, n);
	return 1;
}

/* what follows =, for an object of type t: an array without a length gets one */
Init*
initializer(Type **tp)
{
	Init *first;
	Type *t;
	vlong n;

	first = nil;
	last = &first;
	curbit = nil;
	pending = nil;
	nested = 0;
	t = *tp;
	n = initsub(t, 0);
	if(pending != nil){
		error(pending->pos, "%s given %s", typestr(t), typestr(pending->type));
		pending = nil;
	}
	if(t->kind == Tyarray && t->n < 0)
		*tp = arrayof(t->base, n);
	return first;
}

/* the bytes of a constant at off, little-endian */
static void
putnum(uchar *b, vlong off, vlong size, uvlong v)
{
	int i;

	for(i = 0; i < size; i++)
		b[off+i] = v >> 8*i;
}

/* a bit-field's bits put in its unit's bytes, the others kept */
static void
putbits(uchar *b, vlong off, Field *f, uvlong v)
{
	uvlong u, mask;
	int i;

	u = 0;
	for(i = 0; i < f->type->size; i++)
		u |= (uvlong)b[off+i] << 8*i;
	mask = f->bits == 64 ? ~0ULL : ((1ULL << f->bits) - 1) << f->bitoff;
	u = (u & ~mask) | ((v << f->bitoff) & mask);
	putnum(b, off, f->type->size, u);
}

/* an address known when linking: a symbol and an offset */
static int
staticaddr(Node *n, char **sym, vlong *add)
{
	switch(n->op){
	case Onum:
		*sym = nil;
		*add = n->v;
		return 1;
	case Ocast:
		if(n->type->size != 8)
			return 0;
		return staticaddr(n->l, sym, add);
	case Oaddr:
		if(n->l->op == Ostr || (n->l->op == Ovar && n->l->sym->addr == nil && n->l->sym->asmname != nil)){
			*sym = n->l->sym->asmname;
			*add = 0;
			return 1;
		}
		return 0;
	case Oadd:
	case Osub:
		if(n->r->op != Onum || !staticaddr(n->l, sym, add))
			return 0;
		*add += n->op == Oadd ? (vlong)n->r->v : -(vlong)n->r->v;
		return 1;
	}
	return 0;
}

/* a global's or a static's value: data, its addresses relocations */
void
staticinit(Sym *s, Type *t, Init *list)
{
	uchar *b;
	Reloc *r, **rl;
	Init *i;
	char *sym;
	vlong add, n;

	b = emalloc(t->size + 1);
	r = nil;
	rl = &r;
	for(i = list; i != nil; i = i->next){
		if(i->n->op == Ostr && i->type->kind == Tyarray){
			n = i->n->type->n;
			if(n > i->type->size)
				n = i->type->size;
			memmove(b + i->off, i->n->sym->strbytes, n);
			continue;
		}
		if(isagg(i->type)){
			error(i->n->pos, "a static struct's value must be given in braces");
			continue;
		}
		if(!staticaddr(i->n, &sym, &add)){
			error(i->n->pos, "a global's value must be a constant, or an address and a constant");
			continue;
		}
		if(sym == nil){
			if(i->field != nil)
				putbits(b, i->off, i->field, add);
			else
				putnum(b, i->off, i->type->size, add);
			continue;
		}
		if(i->field != nil){
			error(i->n->pos, "an address in a bit-field");
			continue;
		}
		if(i->type->size != 8){
			error(i->n->pos, "an address in less than 8 bytes");
			continue;
		}
		*rl = emalloc(sizeof **rl);
		(*rl)->off = i->off;
		(*rl)->sym = sym;
		(*rl)->add = add;
		rl = &(*rl)->next;
	}
	gendata(s, b, t, r);
}

/* a local's zeros, then each piece stored */
void
localinit(char *addr, Type *t, Init *list)
{
	Init *i;
	char *a, *v;
	vlong n;

	if(t->kind == Tyarray || isagg(t))
		genzero(addr, t->size);
	for(i = list; i != nil; i = i->next){
		a = addr;
		if(i->off != 0){
			a = newtmp();
			emit("\t%s =l add %s, %lld\n", a, addr, i->off);
		}
		if(i->n->op == Ostr && i->type->kind == Tyarray){
			n = i->n->type->n;
			if(n > i->type->size)
				n = i->type->size;
			emit("\tblit $%s, %s, %lld\n", i->n->sym->asmname, a, n);
			continue;
		}
		v = genexpr(i->n);
		if(i->field != nil)
			genbitstore(a, i->field, v);
		else
			genstore(a, v, i->type);
	}
}
