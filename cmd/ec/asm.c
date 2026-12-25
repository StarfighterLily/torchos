/*
 * asm.c: the assembly ec writes itself (docs/ember.md, "Functions"):
 * naked functions and asm outside functions, kept as they're read and
 * written after QBE's assembly, QBE having no inline assembly. In the
 * text {name} is a parameter's register, as wide as the parameter, a
 * constant's number or a symbol's name; {{ is {.
 */
#include <u.h>
#include <libc.h>
#include <bio.h>
#include "ec.h"

static Buf text;

/* where the parameters arrive: System V's, and AAPCS64's x0 to x7 (w0 to w7 for 32 bits) */
static char *amd64regs[][2] = {
	{"%edi", "%rdi"}, {"%esi", "%rsi"}, {"%edx", "%rdx"},
	{"%ecx", "%rcx"}, {"%r8d", "%r8"}, {"%r9d", "%r9"},
};

enum {
	Namd64regs = 6,
	Narm64regs = 8,
};

/* asm("text" "more"); after the asm */
static Buf
asmstring(void)
{
	Buf b;

	memset(&b, 0, sizeof b);
	expect(Tlparen, "after asm");
	if(tok.kind != Tstr)
		syntax(tok.pos, "asm's text, a string, expected");
	while(tok.kind == Tstr){
		bwrite(&b, tok.s, tok.len);
		next();
	}
	expect(Trparen, "to end asm's text");
	expect(Tsemi, "after asm");
	return b;
}

static void
replace(Buf *o, char *name, Param *ps, Pos p)
{
	Param *q;
	Sym *s;
	int k, wide;

	for(q = ps, k = 0; q != nil; q = q->next, k++)
		if(q->name != nil && strcmp(q->name, name) == 0){
			wide = q->type->size > 4;
			if(machine == Mamd64 && k < Namd64regs)
				bprint(o, "%s", amd64regs[k][wide]);
			else if(machine == Marm64 && k < Narm64regs)
				bprint(o, "%c%d", wide ? 'x' : 'w', k);
			return;
		}
	s = lookup(name);
	if(s != nil && s->kind == Sconst){
		bprint(o, "%lld", (vlong)s->value);
		return;
	}
	if(s != nil && (s->kind == Sfunc || s->kind == Svar) && s->addr == nil && s->asmname != nil){
		bprint(o, "%s", s->asmname);
		return;
	}
	error(p, "{%s} in asm isn't a parameter, a constant or a global", name);
}

static void
substitute(Buf *o, Buf *b, Param *ps, Pos p)
{
	usize i, j;
	char *name;

	for(i = 0; i < b->n; i++){
		if(b->s[i] != '{'){
			bputc(o, b->s[i]);
			continue;
		}
		if(i+1 < b->n && b->s[i+1] == '{'){
			bputc(o, '{');
			i++;
			continue;
		}
		for(j = i+1; j < b->n && b->s[j] != '}' && b->s[j] != '\n'; j++)
			;
		if(j >= b->n || b->s[j] != '}'){
			error(p, "a { in asm without its }");
			return;
		}
		name = emalloc(j - i);
		memmove(name, b->s + i+1, j - i-1);
		replace(o, name, ps, p);
		i = j;
	}
	if(b->n == 0 || b->s[b->n-1] != '\n')
		bputc(o, '\n');
}

/* a naked function's body, at its {: nothing but asm */
void
nakedfunc(Sym *f, Param *ps, Pos pos)
{
	Param *q;
	Buf b;
	Pos p;
	int k, max;

	max = machine == Mamd64 ? Namd64regs : Narm64regs;
	for(q = ps, k = 0; q != nil; q = q->next, k++)
		if(!isscalar(q->type))
			error(q->pos, "a naked function's parameter of %s: only integers and pointers", typestr(q->type));
	if(k > max)
		error(pos, "a naked function with %d parameters: at most %d arrive in registers", k, max);
	if(f->type->variadic)
		error(pos, "a naked function with ...");
	expect(Tlbrace, "to begin a naked function");
	bprint(&text, ".text\n.balign 16\n");
	if(f->storage != Sstatic)
		bprint(&text, ".globl %s\n", f->asmname);
	bprint(&text, "%s:\n", f->asmname);
	while(tok.kind == Kasm){
		p = tok.pos;
		next();
		b = asmstring();
		substitute(&text, &b, ps, p);
		free(b.s);
	}
	if(tok.kind != Trbrace)
		syntax(tok.pos, "a naked function is nothing but asm, not %s", tokname(tok.kind));
	next();
	bprint(&text, ".type %s, @function\n.size %s, .-%s\n", f->asmname, f->asmname, f->asmname);
}

/* asm("..."); outside functions, at the asm */
void
toplevelasm(void)
{
	Buf b;
	Pos p;

	p = tok.pos;
	next();
	b = asmstring();
	bprint(&text, ".text\n");
	substitute(&text, &b, nil, p);
	free(b.s);
}

/* what was kept, after QBE's: nothing if there's none */
void
writeasm(char *file)
{
	Biobuf *b;

	if(text.n == 0)
		return;
	b = Bopen(file, OWRITE);
	if(b == nil){
		fprint(2, "ec: can't create %s: %r\n", file);
		exits("create");
	}
	Bwrite(b, text.s, text.n);
	Bterm(b);
}

void
asminit(void)
{
	text.n = 0;
}
