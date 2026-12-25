/*
 * gen.c: QBE's intermediate language (build/src/qbe/doc/il.txt) from
 * expressions and for functions and data. A function's text is kept
 * until it ends, since every stack slot must be made in its first
 * block, where QBE can make registers of them.
 */
#include <u.h>
#include <libc.h>
#include <bio.h>
#include "ec.h"

Buf body;
Buf allocs;
static int ntmp, nlabel, isended, nstr, ntype;
static char *curblock;	/* the label of the block being written, for phi */

void
bwrite(Buf *b, char *s, usize n)
{
	if(b->n + n + 1 > b->cap){
		b->cap = (b->n + n + 1) * 2;
		b->s = realloc(b->s, b->cap);
		if(b->s == nil){
			fprint(2, "ec: out of memory\n");
			exits("memory");
		}
	}
	memmove(b->s + b->n, s, n);
	b->n += n;
	b->s[b->n] = 0;
}

void
bputc(Buf *b, int c)
{
	char ch;

	ch = c;
	bwrite(b, &ch, 1);
}

void
bprint(Buf *b, char *fmt, ...)
{
	va_list arg;
	char *s;

	va_start(arg, fmt);
	s = vsmprint(fmt, arg);
	va_end(arg);
	bwrite(b, s, strlen(s));
	free(s);
}

/* an instruction in the function's body; after a jump, in a block of its own */
void
emit(char *fmt, ...)
{
	va_list arg;
	char *s;

	if(isended){
		bprint(&body, "@L%d\n", ++nlabel);
		curblock = smprint("@L%d", nlabel);
		isended = 0;
	}
	va_start(arg, fmt);
	s = vsmprint(fmt, arg);
	va_end(arg);
	bwrite(&body, s, strlen(s));
	if(strncmp(s, "\tret", 4) == 0 || strncmp(s, "\tjmp", 4) == 0 || strncmp(s, "\tjnz", 4) == 0 || strncmp(s, "\thlt", 4) == 0)
		isended = 1;
	free(s);
}

char*
newtmp(void)
{
	return smprint("%%.t%d", ++ntmp);
}

int
newlabel(void)
{
	return ++nlabel;
}

void
label(int n)
{
	bprint(&body, "@L%d\n", n);
	curblock = smprint("@L%d", n);
	isended = 0;
}

void
jump(int n)
{
	emit("\tjmp @L%d\n", n);
}

void
branch(char *v, int yes, int no)
{
	emit("\tjnz %s, @L%d, @L%d\n", v, yes, no);
}

int
ended(void)
{
	return isended;
}

void
genbegin(void)
{
	body.n = 0;
	allocs.n = 0;
	if(body.s != nil)
		body.s[0] = 0;
	if(allocs.s != nil)
		allocs.s[0] = 0;
	ntmp = 0;
	isended = 0;
	curblock = "@start";
}

/* a stack slot for a local of type t: the temporary with its address */
char*
slot(Type *t)
{
	char *a;
	int align;
	vlong size;

	a = newtmp();
	align = t->align <= 4 ? 4 : t->align <= 8 ? 8 : 16;
	size = t->size > 0 ? t->size : 1;
	bprint(&allocs, "\t%s =l alloc%d %lld\n", a, align, size);
	return a;
}

/* a string's bytes as data: its symbol */
char*
genstr(char *s, int n)
{
	char *name;
	int i, c;

	name = smprint(".Lstr.%d", nstr++);
	Bprint(out, "data $%s = align 1 { b \"", name);
	for(i = 0; i < n; i++){
		c = (uchar)s[i];
		if(c >= ' ' && c < 0x7f && c != '"' && c != '\\')
			Bputc(out, c);
		else
			Bprint(out, "\\%03o", c);
	}
	Bprint(out, "\", b 0 }\n");
	return name;
}

void
flushdata(void)
{
}

/* a global's or a static's bytes, its addresses where the relocations say */
void
gendata(Sym *s, uchar *b, Type *t, Reloc *r)
{
	vlong off, n, size;
	int align;
	char *sep;

	size = t->size;
	align = t->align < 1 ? 1 : t->align;
	if(s->storage != Sstatic)
		Bprint(out, "export ");
	Bprint(out, "data $%s = align %d { ", s->asmname, align);
	sep = "";
	off = 0;
	if(size == 0)
		Bprint(out, "z 1");
	while(off < size){
		if(r != nil && r->off == off){
			Bprint(out, "%sl $%s + %lld", sep, r->sym, r->add);
			off += 8;
			r = r->next;
		}else if(b[off] == 0){
			for(n = off; n < size && b[n] == 0 && (r == nil || r->off != n); n++)
				;
			Bprint(out, "%sz %lld", sep, n - off);
			off = n;
		}else{
			Bprint(out, "%sb", sep);
			for(; off < size && b[off] != 0 && (r == nil || r->off != off); off++)
				Bprint(out, " %d", b[off]);
		}
		sep = ", ";
	}
	Bprint(out, " }\n");
}

/* n bytes of zeros from addr */
void
genzero(char *addr, vlong n)
{
	vlong off;
	char *a;

	if(n > 128){
		emit("\tcall $memset(l %s, w 0, l %lld)\n", addr, n);
		return;
	}
	for(off = 0; off < n; ){
		a = addr;
		if(off > 0){
			a = newtmp();
			emit("\t%s =l add %s, %lld\n", a, addr, off);
		}
		if(n - off >= 8){
			emit("\tstorel 0, %s\n", a);
			off += 8;
		}else if(n - off >= 4){
			emit("\tstorew 0, %s\n", a);
			off += 4;
		}else if(n - off >= 2){
			emit("\tstoreh 0, %s\n", a);
			off += 2;
		}else{
			emit("\tstoreb 0, %s\n", a);
			off += 1;
		}
	}
}

/* a value of t stored at addr: a struct's value is its address, and it's copied */
void
genstore(char *addr, char *v, Type *t)
{
	if(isagg(t)){
		if(t->size > 64)
			emit("\tcall $memmove(l %s, l %s, l %lld)\n", addr, v, t->size);
		else
			emit("\tblit %s, %s, %lld\n", v, addr, t->size);
		return;
	}
	emit("\t%s %s, %s\n", qbestore(t), v, addr);
}


/* what kind of extension makes a value of f one of t */
static char*
convval(char *v, Type *f, Type *t)
{
	char *r;
	char *op;

	if(t->kind == Tyvoid)
		return v;
	op = nil;
	if(t->size == 8 && f->size < 8 && isint(f))
		op = issigned(f) ? "extsw" : "extuw";
	else if(t->size == 1)
		op = issigned(t) ? "extsb" : "extub";
	else if(t->size == 2)
		op = issigned(t) ? "extsh" : "extuh";
	if(op == nil)
		return v;
	/* a byte or a short is held in a word already extended as its type says */
	r = newtmp();
	emit("\t%s =%c %s %s\n", r, qbebase(t), op, v);
	return r;
}

static char*
load(char *addr, Type *t)
{
	char *r;

	if(t->kind == Tyarray || t->kind == Tyfunc || isagg(t))
		return addr;
	r = newtmp();
	emit("\t%s =%c %s %s\n", r, qbebase(t), qbeload(t), addr);
	return r;
}

/*
 * a struct's QBE type, written before the first function that has one.
 * Bytes are enough: with no floating point every struct is INTEGER on
 * x86-64 and in general registers on AArch64, as its fields would say.
 */
char*
aggname(Type *t)
{
	if(t->qname == nil){
		t->qname = smprint("%s.%d", t->tag != nil ? t->tag : "s", ++ntype);
		Bprint(out, "type :%s = align %d { b %lld }\n", t->qname, t->align, t->size > 0 ? t->size : 1);
	}
	return t->qname;
}

/* a bit-field's value from its unit's: shifted to the top, then back, signed or not */
static char*
bitextract(char *v, Field *f)
{
	char *r;
	int w, c;

	w = f->type->size == 8 ? 64 : 32;
	c = w == 64 ? 'l' : 'w';
	if(w - f->bitoff - f->bits > 0){
		r = newtmp();
		emit("\t%s =%c shl %s, %d\n", r, c, v, w - f->bitoff - f->bits);
		v = r;
	}
	if(w - f->bits > 0){
		r = newtmp();
		emit("\t%s =%c %s %s, %d\n", r, c, issigned(f->type) ? "sar" : "shr", v, w - f->bits);
		v = r;
	}
	return v;
}

/* v put in a bit-field, the unit's other bits kept; what it holds now */
char*
genbitstore(char *unit, Field *f, char *v)
{
	char *old, *t1, *t2, *t3;
	uvlong mask;
	int c;

	c = f->type->size == 8 ? 'l' : 'w';
	mask = f->bits == 64 ? ~0ULL : ((1ULL << f->bits) - 1) << f->bitoff;
	if(c == 'w')
		mask &= 0xFFFFFFFF;
	old = newtmp();
	emit("\t%s =%c %s %s\n", old, c, qbeload(f->type), unit);
	t1 = newtmp();
	emit("\t%s =%c and %s, %lld\n", t1, c, old, (vlong)~mask);
	t2 = newtmp();
	emit("\t%s =%c shl %s, %d\n", t2, c, v, f->bitoff);
	t3 = newtmp();
	emit("\t%s =%c and %s, %lld\n", t3, c, t2, (vlong)mask);
	t2 = newtmp();
	emit("\t%s =%c or %s, %s\n", t2, c, t1, t3);
	emit("\t%s %s, %s\n", qbestore(f->type), t2, unit);
	return bitextract(t2, f);
}

static char*
bitread(char *unit, Field *f)
{
	char *v;

	v = newtmp();
	emit("\t%s =%c %s %s\n", v, f->type->size == 8 ? 'l' : 'w', qbeload(f->type), unit);
	return bitextract(v, f);
}

/* an lvalue's value, from its address */
static char*
genexpr_at(Node *n, char *addr)
{
	return load(addr, n->type);
}

char*
genaddr(Node *n)
{
	switch(n->op){
	case Ovar:
		if(n->sym->addr != nil)
			return n->sym->addr;
		return smprint("$%s", n->sym->asmname);
	case Ostr:
		return smprint("$%s", n->sym->asmname);
	case Oderef:
		return genexpr(n->l);
	}
	/* a struct that's a call's or an assignment's value is its address already */
	if(isagg(n->type))
		return genexpr(n);
	error(n->pos, "an address can't be taken of this");
	return "0";
}

static char*
gencall(Node *n)
{
	Buf b;
	char **v, *f, *r, *rt;
	int i, nparams;
	Param *p;
	Type *ft;

	ft = n->ftype;
	v = emalloc((n->nargs + 1) * sizeof *v);
	for(i = 0; i < n->nargs; i++)
		v[i] = genexpr(n->args[i]);
	if(n->l->op == Oaddr && n->l->l->op == Ovar && n->l->l->sym->kind == Sfunc)
		f = smprint("$%s", n->l->l->sym->asmname);
	else
		f = genexpr(n->l);
	nparams = 0;
	for(p = ft->params; p != nil; p = p->next)
		nparams++;
	memset(&b, 0, sizeof b);
	for(i = 0; i < n->nargs; i++){
		if(i == nparams && ft->variadic)
			bprint(&b, "..., ");
		bprint(&b, "%s %s, ", qbeabi(n->args[i]->type), v[i]);
	}
	if(n->nargs == nparams && ft->variadic)
		bprint(&b, "..., ");
	if(b.n >= 2)
		b.s[b.n -= 2] = 0;
	rt = ft->base->kind == Tyvoid ? nil : qbeabi(ft->base);
	if(rt == nil){
		emit("\tcall %s(%s)\n", f, b.s != nil ? b.s : "");
		return "0";
	}
	r = newtmp();
	emit("\t%s =%s call %s(%s)\n", r, rt, f, b.s != nil ? b.s : "");
	if(ft->base->size < 4 && isint(ft->base)){
		/* a byte or a short comes back with its high bits unspecified */
		v[0] = newtmp();
		emit("\t%s =w %s %s\n", v[0], ft->base->size == 1 ? (issigned(ft->base) ? "extsb" : "extub") : (issigned(ft->base) ? "extsh" : "extuh"), r);
		return v[0];
	}
	return r;
}

/* a value as a word that's 0 or not: a long's or a pointer's compared with 0 */
static char*
truth(Node *n)
{
	char *v, *t;

	v = genexpr(n);
	if(qbebase(n->type) == 'w')
		return v;
	t = newtmp();
	emit("\t%s =w cnel %s, 0\n", t, v);
	return t;
}

static char *cmpops[][2] = {
	[Oeq] = {"eq", "eq"}, [One] = {"ne", "ne"},
	[Olt] = {"slt", "ult"}, [Ole] = {"sle", "ule"},
	[Ogt] = {"sgt", "ugt"}, [Oge] = {"sge", "uge"},
};

static char*
cmp(Node *n)
{
	char *l, *r, *t;

	l = genexpr(n->l);
	r = genexpr(n->r);
	t = newtmp();
	emit("\t%s =w c%s%c %s, %s\n", t, cmpops[n->op][!issigned(n->ot)], qbebase(n->ot), l, r);
	return t;
}

/* jump to yes if n is true, else to no */
void
gencond(Node *n, int yes, int no)
{
	int mid;

	switch(n->op){
	case Onum:
		jump(n->v ? yes : no);
		return;
	case Oandand:
		mid = newlabel();
		gencond(n->l, mid, no);
		label(mid);
		gencond(n->r, yes, no);
		return;
	case Ooror:
		mid = newlabel();
		gencond(n->l, yes, mid);
		label(mid);
		gencond(n->r, yes, no);
		return;
	case Oeq: case One: case Olt: case Ole: case Ogt: case Oge:
		branch(cmp(n), yes, no);
		return;
	}
	branch(truth(n), yes, no);
}

/* the arithmetic of op, in type t */
static char*
arith(int op, Type *t, char *l, char *r)
{
	char *v, *o;

	switch(op){
	case Oadd: o = "add"; break;
	case Osub: o = "sub"; break;
	case Omul: o = "mul"; break;
	case Odiv: o = issigned(t) ? "div" : "udiv"; break;
	case Omod: o = issigned(t) ? "rem" : "urem"; break;
	case Oshl: o = "shl"; break;
	case Oshr: o = issigned(t) ? "sar" : "shr"; break;
	case Oand: o = "and"; break;
	case Oor: o = "or"; break;
	case Oxor: o = "xor"; break;
	default:
		o = "?";
	}
	v = newtmp();
	emit("\t%s =%c %s %s, %s\n", v, qbebase(t), o, l, r);
	return v;
}

/* a value that's one of two, by which block it came from */
static char*
phi(Type *t, char *a, char *froma, char *b, char *fromb)
{
	char *v;

	v = newtmp();
	bprint(&body, "\t%s =%c phi %s %s, %s %s\n", v, qbebase(t), froma, a, fromb, b);
	return v;
}

static char*
genlogical(Node *n)
{
	int yes, no, end;
	char *from1, *from2;

	yes = newlabel();
	no = newlabel();
	end = newlabel();
	gencond(n, yes, no);
	label(yes);
	jump(end);
	from1 = curblock;
	label(no);
	jump(end);
	from2 = curblock;
	label(end);
	return phi(&tyint, "1", from1, "0", from2);
}

static char*
gencondexpr(Node *n)
{
	int yes, no, end;
	char *a, *b, *froma, *fromb;

	yes = newlabel();
	no = newlabel();
	end = newlabel();
	gencond(n->l, yes, no);
	label(yes);
	a = genexpr(n->r);
	froma = curblock;
	jump(end);
	label(no);
	b = genexpr(n->x);
	fromb = curblock;
	jump(end);
	label(end);
	if(n->type->kind == Tyvoid)
		return "0";
	return phi(n->type, a, froma, b, fromb);
}

/* min, max, abs */
static char*
genbuiltin(Node *n)
{
	char *a, *b, *c, *v, *froma, *fromb;
	int yes, no, end;

	a = genexpr(n->l);
	if(n->sub == 2){
		b = newtmp();
		emit("\t%s =%c sub 0, %s\n", b, qbebase(n->ot), a);
		c = newtmp();
		emit("\t%s =w cslt%c %s, 0\n", c, qbebase(n->ot), a);
	}else{
		b = genexpr(n->r);
		c = newtmp();
		emit("\t%s =w c%s%c %s, %s\n", c, issigned(n->ot) ? "slt" : "ult", qbebase(n->ot), a, b);
		if(n->sub == 1){
			v = a;
			a = b;
			b = v;
		}
	}
	/* min: a if a < b; max: b if a < b; abs: -a if a < 0 */
	yes = newlabel();
	no = newlabel();
	end = newlabel();
	branch(c, yes, no);
	label(yes);
	jump(end);
	froma = curblock;
	label(no);
	jump(end);
	fromb = curblock;
	label(end);
	if(n->sub == 2)
		return phi(n->type, b, froma, a, fromb);
	return phi(n->type, a, froma, b, fromb);
}

/* l op= r, ++ and --: the old value, the new one stored */
static char*
genmodify(Node *n)
{
	char *a, *old, *v, *r, *res;
	Type *lt, *ot;
	int op;

	lt = n->l->type;
	if(n->l->op == Ofield){
		a = genexpr(n->l->l);
		old = bitread(a, n->l->field);
	}else{
		a = genaddr(n->l);
		old = genexpr_at(n->l, a);
	}
	if(n->op == Oasgop){
		ot = n->ot;
		op = n->sub;
		r = genexpr(n->r);
	}else{
		ot = lt->kind == Typtr ? &tylong : (lt->size == 8 ? lt : &tyint);
		op = Oadd;
		r = smprint("%lld", (vlong)n->v);
	}
	v = arith(op, ot, convval(old, lt, ot), r);
	res = convval(v, ot, lt);
	if(n->l->op == Ofield)
		res = genbitstore(a, n->l->field, res);
	else
		emit("\t%s %s, %s\n", qbestore(lt), res, a);
	if(n->op == Opostinc)
		return old;
	return res;
}

char*
genexpr(Node *n)
{
	char *a, *r;

	switch(n->op){
	case Onum:
		return smprint("%lld", (vlong)n->v);
	case Ostr:
	case Ovar:
	case Oderef:
		return genexpr_at(n, genaddr(n));
	case Oaddr:
		return genaddr(n->l);
	case Ofield:
		return bitread(genexpr(n->l), n->field);
	case Ocast:
		return convval(genexpr(n->l), n->l->type, n->type);
	case Ocall:
		return gencall(n);
	case Oadd: case Osub: case Omul: case Odiv: case Omod:
	case Oshl: case Oshr: case Oand: case Oor: case Oxor:
		a = genexpr(n->l);
		r = genexpr(n->r);
		return arith(n->op, n->type, a, r);
	case Oeq: case One: case Olt: case Ole: case Ogt: case Oge:
		return cmp(n);
	case Oandand:
	case Ooror:
		return genlogical(n);
	case Ocond:
		return gencondexpr(n);
	case Ocomma:
		genexpr(n->l);
		return genexpr(n->r);
	case Oassign:
		if(n->l->op == Ofield){
			a = genexpr(n->l->l);
			return genbitstore(a, n->l->field, genexpr(n->r));
		}
		a = genaddr(n->l);
		r = genexpr(n->r);
		genstore(a, r, n->l->type);
		return r;
	case Oasgop:
	case Opreinc:
	case Opostinc:
		return genmodify(n);
	case Obuiltin:
		return genbuiltin(n);
	case Ovastart:
		emit("\tvastart %s\n", genexpr(n->l));
		return "0";
	case Ovaarg:
		/* what's passed to ... is a word or a long: a byte's or a short's is cut from the word */
		a = newtmp();
		emit("\t%s =%c vaarg %s\n", a, qbebase(n->type), genexpr(n->l));
		if(n->type->size < 4)
			return convval(a, &tyint, n->type);
		return a;
	case Ovaend:
		genexpr(n->l);
		return "0";
	}
	error(n->pos, "ec can't yet compile this (op %d)", n->op);
	return "0";
}

/* a function, once its body is done */
void
genfunc(Sym *f, char *sig)
{
	Type *rt;
	char *abi;

	rt = f->type->base;
	abi = rt->kind == Tyvoid ? "" : qbeabi(rt);	/* first: it may write a type */
	if(f->storage != Sstatic)
		Bprint(out, "export ");
	Bprint(out, "function %s%s$%s(%s) {\n@start\n", abi, rt->kind == Tyvoid ? "" : " ", f->asmname, sig);
	if(allocs.s != nil)
		Bwrite(out, allocs.s, allocs.n);
	if(body.s != nil)
		Bwrite(out, body.s, body.n);
	Bprint(out, "}\n");
}
