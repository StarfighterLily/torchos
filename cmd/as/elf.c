/*
 * elf.c: the values owed, settled or made relocations, and the object
 * written (the System V gABI, "Object Files"), laid out as LLVM's
 * ELFObjectWriter lays it out: the section headers null, .strtab, each
 * section with its .rela after it, then .symtab; in the file, the
 * sections' contents in their order, the symbol table, the relocations,
 * the one string table, and the headers. The symbol table has the
 * locals first and then the rest, each in the order first seen, and a
 * section's own symbol only if a relocation needs it. The string table
 * is sorted by the names read backwards, and a name that ends the one
 * before it shares its bytes (LLVM's StringTableBuilder).
 */

#include "as.h"

typedef struct Str Str;
struct Str {
	char	*s;
	int	len;
	vlong	off;
};

static Str	*strs;
static int	nstr;
static int	capstr;
static vlong	strsize;

static void
addrel(Sect *s, vlong off, int type, Sym *y, vlong addend)
{
	Reloc *r;

	if(s->nrel == s->caprel){
		s->caprel = s->caprel*2 + 16;
		s->rel = erealloc(s->rel, s->caprel * sizeof s->rel[0]);
	}
	r = &s->rel[s->nrel++];
	r->off = off;
	r->type = type;
	r->sym = y;
	r->addend = addend;
	if(y != nil)
		y->inreloc = 1;
}

static int
islocal(Sym *s)
{
	return !s->global && s->bind == STB_LOCAL;
}

/* one value owed: settled here if it can be, else a relocation */
static void
settlefix(Sect *s, Frag *f, Fix *x)
{
	Sym *a, *b, *y;
	vlong c, p, v;
	int type;

	a = x->e.add;
	b = x->e.sub;
	c = x->e.off;
	p = f->addr + x->off;
	lineno = x->line;
	if(b != nil){
		if(b->sect == nil){
			error("%s, subtracted, isn't defined", b->name);
			return;
		}
		if(a != nil && a->sect == b->sect){
			c += symaddr(a) - symaddr(b);
			a = nil;
		}else if(b->sect == s && !x->pcrel && x->kind == Kdata){
			/* a - . : relative to where it's written */
			x->pcrel = 1;
			c += p - symaddr(b);
		}else{
			error("%s - %s: not in one section", a != nil ? a->name : "", b->name);
			return;
		}
	}
	if(a == nil){
		if(x->pcrel){
			/* a jump or call to a number: relative to no symbol at all */
			type = arch->reltype(x, nil);
			if(type < 0){
				error("a value relative to a number");
				return;
			}
			addrel(s, p, type, nil, c - x->pcadj);
			arch->apply(x, f->buf + x->off, 0);
			return;
		}
		arch->apply(x, f->buf + x->off, c);
		return;
	}
	if(a->sect == nil && !a->common){
		if(a->temp){
			error("%s isn't defined", a->name);
			return;
		}
		if(a->bind == STB_LOCAL)
			a->bind = STB_GLOBAL;
		a->global = 1;
	}
	if(x->pcrel)
		c -= x->pcadj;
	if(x->pcrel && a->sect == s && islocal(a) && x->e.spec == Snone){
		v = symaddr(a) + c - p;
		arch->apply(x, f->buf + x->off, v);
		return;
	}
	type = arch->reltype(x, a);
	if(type < 0)
		return;
	switch(x->e.spec){
	case Stpoff:
	case Sgottpoff:
	case Sgottprel:
	case Sgottprello12:
	case Stprelhi12:
	case Stprello12:
	case Stprello12nc:
		a->type = STT_TLS;
	}
	y = a;
	/* LLVM's shouldRelocateWithSymbol: a local's relocation is its section's, but for a GOT's, a TLS's, or in a section of merged constants */
	if(a->sect != nil && islocal(a) && !(a->sect->flags & SHF_TLS) && !arch->withsym(x)
	&& !((a->sect->flags & SHF_MERGE) && c != 0)){
		y = a->sect->sym;
		c += symaddr(a);
	}
	addrel(s, p, type, y, c);
	arch->apply(x, f->buf + x->off, 0);
}

void
settle(void)
{
	Sect *s;
	Frag *f;
	Sym *y;
	int i;
	vlong v;

	for(s = sects; s != nil; s = s->next)
		for(f = s->first; f != nil; f = f->next)
			if(f->kind == Fjump)
				arch->jump(f);
	for(s = sects; s != nil; s = s->next)
		for(f = s->first; f != nil; f = f->next)
			for(i = 0; i < f->nfix; i++)
				settlefix(s, f, &f->fix[i]);
	for(y = syms; y != nil; y = y->link){
		if(!y->hassize)
			continue;
		if(y->size.sub != nil && y->size.add != nil && y->size.add->sect != nil && y->size.add->sect == y->size.sub->sect){
			y->size.off += symaddr(y->size.add) - symaddr(y->size.sub);
			y->size.add = y->size.sub = nil;
		}
		if(!isconst(&y->size, &v)){
			error(".size %s: not a number once laid out", y->name);
			continue;
		}
		y->size.off = v;
	}
	lineno = 0;
}

/* the order the names are sorted in: by their last bytes first, the larger first */
static int
tailcmp(const void *va, const void *vb)
{
	Str *a, *b;
	int i, ca, cb;

	a = (Str*)va;
	b = (Str*)vb;
	for(i = 0; ; i++){
		ca = i < a->len ? (uchar)a->s[a->len-1-i] : -1;
		cb = i < b->len ? (uchar)b->s[b->len-1-i] : -1;
		if(ca != cb)
			return cb - ca;
		if(ca == -1)
			return 0;
	}
}

static void
addstr(char *s)
{
	int i;

	if(s[0] == 0)
		return;
	for(i = 0; i < nstr; i++)
		if(strcmp(strs[i].s, s) == 0)
			return;
	if(nstr == capstr){
		capstr = capstr*2 + 64;
		strs = erealloc(strs, capstr * sizeof strs[0]);
	}
	strs[nstr].s = s;
	strs[nstr].len = strlen(s);
	nstr++;
}

static void
laystrs(void)
{
	Str *prev;
	int i;

	qsort(strs, nstr, sizeof strs[0], tailcmp);
	strsize = 1;
	prev = nil;
	for(i = 0; i < nstr; i++){
		if(prev != nil && prev->len >= strs[i].len
		&& memcmp(prev->s + prev->len - strs[i].len, strs[i].s, strs[i].len) == 0){
			strs[i].off = strsize - strs[i].len - 1;
			continue;
		}
		strs[i].off = strsize;
		strsize += strs[i].len + 1;
		prev = &strs[i];
	}
}

static vlong
stroff(char *s)
{
	int i;

	if(s[0] == 0)
		return 0;
	for(i = 0; i < nstr; i++)
		if(strcmp(strs[i].s, s) == 0)
			return strs[i].off;
	fatal("internal error: %s not in the string table", s);
}

/* the symbols the table has */
static int
insymtab(Sym *s)
{
	if(s->secsym != nil)
		return s->inreloc;
	if(s->temp)
		return s->inreloc;
	return 1;
}

typedef struct Out Out;
struct Out {
	uchar	*buf;
	vlong	len;
	vlong	cap;
};

static void
grow(Out *o, vlong n)
{
	if(o->len + n > o->cap){
		o->cap = o->cap*2 + n + 4096;
		o->buf = erealloc(o->buf, o->cap);
	}
}

static void
put(Out *o, u64 v, int n)
{
	int i;

	grow(o, n);
	for(i = 0; i < n; i++)
		o->buf[o->len++] = i < 8 ? v >> 8*i : 0;
}

static void
putbytes(Out *o, uchar *p, vlong n)
{
	grow(o, n);
	memmove(o->buf + o->len, p, n);
	o->len += n;
}

static void
pad(Out *o, vlong align)
{
	while(o->len % align)
		put(o, 0, 1);
}

static void
contents(Out *o, Sect *s)
{
	Frag *f;
	vlong n;

	for(f = s->first; f != nil; f = f->next){
		switch(f->kind){
		case Fdata:
		case Fjump:
			putbytes(o, f->buf, f->size);
			break;
		case Fzero:
			grow(o, f->size);
			memset(o->buf + o->len, 0, f->size);
			o->len += f->size;
			break;
		case Falign:
			n = f->size;
			grow(o, n);
			if(f->fill < 0)
				arch->nops(o->buf + o->len, n);
			else
				memset(o->buf + o->len, f->fill, n);
			o->len += n;
			break;
		}
	}
}

static void
shdr(Out *o, char *name, u32 type, u64 flags, vlong off, vlong size, u32 link, u32 info, vlong align, vlong ent)
{
	put(o, stroff(name), 4);
	put(o, type, 4);
	put(o, flags, 8);
	put(o, 0, 8);
	put(o, off, 8);
	put(o, size, 8);
	put(o, link, 4);
	put(o, info, 4);
	put(o, align, 8);
	put(o, ent, 8);
}

uchar*
elfwrite(vlong *np)
{
	Out o;
	Sect *s;
	Sym *y;
	Sym **tab;
	int nsym, nlocal, nsect, symtabindex, i, pass;
	vlong symoff, stroffset, shoff;
	Reloc *r;

	memset(&o, 0, sizeof o);

	/* the section headers' numbers */
	nsect = 2;
	for(s = sects; s != nil; s = s->next){
		s->index = nsect++;
		if(s->nrel > 0){
			s->relname = emalloc(strlen(s->name) + 6);
			snprint(s->relname, strlen(s->name) + 6, ".rela%s", s->name);
			s->relindex = nsect++;
		}
	}
	symtabindex = nsect++;

	/* the symbol table: the locals, then the rest */
	nsym = 1;
	for(y = syms; y != nil; y = y->link)
		if(insymtab(y))
			nsym++;
	tab = emalloc(nsym * sizeof tab[0]);
	nsym = 1;
	nlocal = 1;
	for(pass = 0; pass < 2; pass++)
		for(y = syms; y != nil; y = y->link){
			if(!insymtab(y))
				continue;
			if(y->sect == nil && !y->common && !y->abs && y->bind == STB_LOCAL)
				y->bind = STB_GLOBAL;
			if((y->bind == STB_LOCAL) != (pass == 0))
				continue;
			y->index = nsym;
			tab[nsym++] = y;
			if(pass == 0)
				nlocal = nsym;
		}

	/* the names */
	addstr(".strtab");
	addstr(".symtab");
	for(s = sects; s != nil; s = s->next){
		addstr(s->name);
		if(s->relname != nil)
			addstr(s->relname);
	}
	for(i = 1; i < nsym; i++)
		if(tab[i]->secsym == nil)
			addstr(tab[i]->name);
	laystrs();

	/* the header, filled in at the end */
	put(&o, 0x464c457f, 4);
	put(&o, 2, 1);		/* ELFCLASS64 */
	put(&o, 1, 1);		/* ELFDATA2LSB */
	put(&o, 1, 1);		/* EV_CURRENT */
	put(&o, 0, 9);
	put(&o, 1, 2);		/* ET_REL */
	put(&o, arch->machine, 2);
	put(&o, 1, 4);
	put(&o, 0, 8);		/* e_entry */
	put(&o, 0, 8);		/* e_phoff */
	put(&o, 0, 8);		/* e_shoff: below */
	put(&o, 0, 4);		/* e_flags */
	put(&o, 64, 2);		/* e_ehsize */
	put(&o, 0, 2);
	put(&o, 0, 2);
	put(&o, 64, 2);		/* e_shentsize */
	put(&o, nsect, 2);
	put(&o, 1, 2);		/* e_shstrndx: .strtab */

	for(s = sects; s != nil; s = s->next){
		pad(&o, s->align);
		s->fileoff = o.len;
		if(s->type != SHT_NOBITS)
			contents(&o, s);
	}

	pad(&o, 8);
	symoff = o.len;
	put(&o, 0, 24);
	for(i = 1; i < nsym; i++){
		y = tab[i];
		put(&o, y->secsym != nil ? 0 : stroff(y->name), 4);
		put(&o, y->bind<<4 | y->type, 1);
		put(&o, y->vis, 1);
		if(y->common){
			put(&o, SHN_COMMON, 2);
			put(&o, y->calign, 8);
			put(&o, y->csize, 8);
		}else if(y->abs){
			put(&o, SHN_ABS, 2);	/* the value it was last set to, as LLVM's */
			put(&o, y->absval, 8);
			put(&o, 0, 8);
		}else{
			put(&o, y->sect != nil ? y->sect->index : 0, 2);
			put(&o, y->sect != nil && y->secsym == nil ? symaddr(y) : 0, 8);
			put(&o, y->hassize ? y->size.off : 0, 8);
		}
	}

	for(s = sects; s != nil; s = s->next){
		if(s->nrel == 0)
			continue;
		pad(&o, 8);
		s->reloff = o.len;
		for(i = 0; i < s->nrel; i++){
			r = &s->rel[i];
			put(&o, r->off, 8);
			put(&o, (u64)(r->sym != nil ? r->sym->index : 0) << 32 | (u32)r->type, 8);
			put(&o, r->addend, 8);
		}
	}

	stroffset = o.len;
	put(&o, 0, 1);
	for(i = 0; i < nstr; i++)
		if(o.len < stroffset + strs[i].off + 1){
			putbytes(&o, (uchar*)strs[i].s, strs[i].len);
			put(&o, 0, 1);
		}

	pad(&o, 8);
	shoff = o.len;
	put(&o, 0, 64);
	shdr(&o, ".strtab", SHT_STRTAB, 0, stroffset, strsize, 0, 0, 1, 0);
	for(s = sects; s != nil; s = s->next){
		shdr(&o, s->name, s->type, s->flags, s->fileoff, s->size, 0, 0, s->align, s->entsize);
		if(s->nrel > 0)
			shdr(&o, s->relname, SHT_RELA, SHF_INFO_LINK, s->reloff, 24*s->nrel, symtabindex, s->index, 8, 24);
	}
	shdr(&o, ".symtab", SHT_SYMTAB, 0, symoff, 24*nsym, 1, nlocal, 8, 24);
	for(i = 0; i < 8; i++)
		o.buf[0x28+i] = shoff >> 8*i;
	*np = o.len;
	return o.buf;
}
