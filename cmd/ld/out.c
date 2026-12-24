/*
 * out.c: the executable (ld.h). After the output sections come lld's
 * own: .symtab (each object's kept local symbols, the file's name
 * first, objects in the order read; then the table's symbols in the
 * order first seen, those of hidden visibility moved to the end of
 * their object's locals), .shstrtab (the sections' names, in order) and
 * .strtab (each symbol's name as it was added, none shared). The file
 * is the ELF header, the layout's program headers (a program's text and
 * read-only data, then data and BSS; the kernel's four), each loaded section at an offset congruent to its
 * address, the rest after, and the section headers last. Relocations
 * are settled as they're written: the machine's (amd64.c, arm64.c) in
 * what's loaded; in DWARF's sections, an address, or 0 for what wasn't
 * kept, as lld's tombstone is.
 */

#include "ld.h"

typedef struct Ent Ent;
struct Ent {
	Sym	*sym;
	Obj	*file;		/* whose locals it goes with */
	int	local;
	u32	name;
};

static Ent	*ent;
static int	nent;
static int	capent;
static char	*strbuf;
static u32	nstr;
static u32	capstr;
static Osec	*symsec, *shstrsec, *strsec;

int
checkint(Isec *s, Rela *r, vlong v, int bits)
{
	vlong lo, hi;

	lo = -((vlong)1 << (bits-1));
	hi = ((vlong)1 << (bits-1)) - 1;
	if(v >= lo && v <= hi)
		return 1;
	error("%s: relocation %u out of range: %lld is not in [%lld, %lld]; references %s",
		where(s, r->off), r->type, v, lo, hi, s->obj->sym[r->sym]->name);
	return 0;
}

int
checkuint(Isec *s, Rela *r, u64 v, int bits)
{
	if(bits >= 64 || v <= ((u64)1 << bits) - 1)
		return 1;
	error("%s: relocation %u out of range: %llu is not in [0, %llu]; references %s",
		where(s, r->off), r->type, (unsigned long long)v, (unsigned long long)(((u64)1 << bits) - 1),
		s->obj->sym[r->sym]->name);
	return 0;
}

/* lld's checkIntUInt: either reading will do */
int
checkintuint(Isec *s, Rela *r, u64 v, int bits)
{
	vlong sv;

	sv = v;
	if(sv >= -((vlong)1 << (bits-1)) && v <= ((u64)1 << bits) - 1)
		return 1;
	error("%s: relocation %u out of range: %lld is not in [%lld, %llu]; references %s",
		where(s, r->off), r->type, sv, -((vlong)1 << (bits-1)), (unsigned long long)(((u64)1 << bits) - 1),
		s->obj->sym[r->sym]->name);
	return 0;
}

void
badrel(Isec *s, Rela *r)
{
	error("%s: a relocation of type %u: not yet", where(s, r->off), r->type);
}

static void
addstr(char *s, u32 *off)
{
	u32 n;

	if(*s == 0){
		*off = 0;
		return;
	}
	n = strlen(s)+1;
	if(nstr + n > capstr){
		capstr = (capstr + n) * 2;
		strbuf = erealloc(strbuf, capstr);
	}
	*off = nstr;
	memmove(strbuf+nstr, s, n);
	nstr += n;
}

static void
addent(Sym *s, Obj *file, int local)
{
	if(nent == capent){
		capent = capent ? 2*capent : 1024;
		ent = erealloc(ent, capent*sizeof ent[0]);
	}
	ent[nent].sym = s;
	ent[nent].file = file;
	ent[nent].local = local;
	addstr(s->name, &ent[nent].name);
	nent++;
}

/* lld's includeInSymtab, for a defined symbol: in a merged section, only if its piece is kept */
static int
inpiece(Sym *s)
{
	if(s->sec == nil || s->sec->kind != Imerge || (s->local && s->type == STT_SECTION))
		return 1;
	return pieceat(s->sec, s->value)->live;
}

static int
isdef(Sym *s)
{
	return s->kind == Kdef && !s->discarded;
}

/* the symbols written, in lld's order; returns how many are local */
static int
symbols(void)
{
	Obj *o, **files;
	Ent *sorted;
	Sym *s;
	int i, j, k, nfile, nloc, vis;

	/* the table starts with a NUL */
	capstr = 4096;
	strbuf = emalloc(capstr);
	nstr = 1;
	for(o = objs; o != nil; o = o->next)
		for(i = 1; i < o->firstglobal; i++){
			s = o->sym[i];
			if(!isdef(s) || !inpiece(s) || s->type == STT_SECTION)
				continue;
			if(strncmp(s->name, ".L", 2) == 0 && s->sec != nil && (s->sec->flags & SHF_MERGE))
				continue;
			addent(s, o, 1);
		}
	for(i = 0; i < nsymtab; i++){
		s = symtab[i];
		if(!s->usedobj)
			continue;
		if(isdef(s)){
			if(!inpiece(s))
				continue;
		}else if(!s->used)
			continue;
		vis = s->other & 3;
		addent(s, s->file, vis != STV_DEFAULT && vis != 3);
	}
	/* locals first, grouped by file in the order each file was first met */
	sorted = emalloc((nent+1)*sizeof sorted[0]);
	files = emalloc((nent+1)*sizeof files[0]);
	nfile = 0;
	nloc = 0;
	for(i = 0; i < nent; i++){
		if(!ent[i].local)
			continue;
		nloc++;
		for(j = 0; j < nfile; j++)
			if(files[j] == ent[i].file)
				break;
		if(j == nfile)
			files[nfile++] = ent[i].file;
	}
	k = 0;
	for(j = 0; j < nfile; j++)
		for(i = 0; i < nent; i++)
			if(ent[i].local && ent[i].file == files[j])
				sorted[k++] = ent[i];
	for(i = 0; i < nent; i++)
		if(!ent[i].local)
			sorted[k++] = ent[i];
	free(ent);
	free(files);
	ent = sorted;
	return nloc;
}

static void
writesyms(uchar *p)
{
	Sym *s;
	Osec *x;
	int i, bind;

	p += Symsize;
	for(i = 0; i < nent; i++, p += Symsize){
		s = ent[i].sym;
		bind = ent[i].local ? STB_LOCAL : s->bind;
		put32(p, ent[i].name);
		p[4] = bind<<4 | (s->type & 15);
		p[5] = s->other;
		if(isdef(s)){
			x = symosec(s);
			put16(p+6, x != nil ? x->index : SHN_ABS);
			put64(p+8, symva(s, 0));
			put64(p+16, s->size);
		}else{
			put16(p+6, SHN_UNDEF);
			put64(p+8, 0);
			put64(p+16, 0);
		}
	}
}

/* the relocation's symbol isn't defined (a weak one, if it's not an error) */
int
relundef(Isec *s, Rela *r)
{
	Sym *sym;

	sym = s->obj->sym[r->sym];
	return sym->kind != Kdef || sym->discarded;
}

/* what a relocation's symbol and addend come to (S+A), and that the symbol is defined */
u64
relval(Isec *s, Rela *r)
{
	Sym *sym;

	sym = s->obj->sym[r->sym];
	if(sym->kind != Kdef || sym->discarded){
		if(sym->bind != STB_WEAK && r->sym != 0 && !sym->said){
			error("%s: undefined (referenced by %s)", sym->name, where(s, r->off));
			sym->said = 1;
		}
		return r->addend;
	}
	return symva(sym, r->addend) + r->addend;
}

/* a debugging section's relocations: addresses, or the tombstone for what wasn't kept */
static void
nonalloc(Isec *s, uchar *buf)
{
	Rela *r;
	Sym *sym;
	int i;

	for(i = 0; i < s->nrel; i++){
		r = &s->rel[i];
		sym = s->obj->sym[r->sym];
		if(sym->kind != Kdef || sym->discarded)
			arch->relocabs(s, r, buf + r->off, 0, 1);
		else
			arch->relocabs(s, r, buf + r->off, symva(sym, r->addend) + r->addend, 0);
	}
}

static void
fill(uchar *p, u64 n, uchar *f)
{
	u64 i;

	for(i = 0; i < n; i++)
		p[i] = f[i & 3];
}

static void
writesect(Osec *x, uchar *buf)
{
	Isec *s;
	int i, j, k, nonzero;
	u64 e;

	nonzero = (x->flags & SHF_EXECINSTR) && get32(arch->fill) != 0;
	if(nonzero)
		fill(buf, x->nisec > 0 ? x->isec[0]->off : x->size, arch->fill);
	for(i = 0; i < x->nisec; i++){
		s = x->isec[i];
		if(s->kind == Isynth){
			for(j = 0; j < Nshard; j++)
				for(k = 0; k < (int)s->shard[j].nent; k++)
					memmove(buf + s->off + s->shardoff[j] + s->shard[j].ent[k].off,
						s->shard[j].ent[k].p, s->shard[j].ent[k].len);
		}else if(s->type != SHT_NOBITS){
			memmove(buf + s->off, s->data, s->size);
			if(x->flags & SHF_ALLOC)
				arch->reloc(s, buf + s->off, x->addr + s->off);
			else
				nonalloc(s, buf + s->off);
		}
		if(nonzero){
			e = i+1 < x->nisec ? x->isec[i+1]->off : x->size;
			fill(buf + s->off + s->size, e - (s->off + s->size), arch->fill);
		}
	}
}

static Osec*
synth(char *name, u32 type, u64 align, u64 entsize)
{
	Osec *x, **l;

	x = emalloc(sizeof *x);
	x->name = name;
	x->type = type;
	x->align = align;
	x->entsize = entsize;
	x->seg = Snone;
	for(l = &osecs; *l != nil; l = &(*l)->next)
		;
	*l = x;
	return x;
}

static u64
alignup(u64 v, u64 a)
{
	return (v + a-1) & ~(a-1);
}

/* the segment's first and last sections and its alignment (lld's PhdrEntry) */
typedef struct Seg Seg;
struct Seg {
	Osec	*first;
	Osec	*last;
	u64	align;
	int	flags;
};

uchar*
output(vlong *np)
{
	Osec *x;
	Seg seg[Maxseg];
	int i, nsec, nloc, nph;
	u64 off, shoff, size;
	uchar *buf, *h, *p, *shstr;
	u32 nshstr, *names;
	char **shnames;
	Sym *e;

	nloc = 0;
	if(!strip){
		nloc = symbols();
		symsec = synth(".symtab", SHT_SYMTAB, 8, Symsize);
	}
	shstrsec = synth(".shstrtab", SHT_STRTAB, 1, 0);
	if(!strip){
		strsec = synth(".strtab", SHT_STRTAB, 1, 0);
		symsec->size = (nent+1)*Symsize;
		symsec->info = nloc+1;
		strsec->size = nstr;
	}
	nsec = 0;
	for(x = osecs; x != nil; x = x->next)
		x->index = ++nsec;
	if(!strip)
		symsec->link = strsec->index;
	/* .shstrtab: each name once, in order */
	shnames = emalloc((nsec+1)*sizeof shnames[0]);
	names = emalloc((nsec+1)*sizeof names[0]);
	nshstr = 1;
	i = 0;
	for(x = osecs; x != nil; x = x->next){
		int j;

		for(j = 0; j < i; j++)
			if(strcmp(shnames[j], x->name) == 0)
				break;
		if(j < i)
			x->shname = names[j];
		else{
			x->shname = nshstr;
			nshstr += strlen(x->name)+1;
		}
		shnames[i] = x->name;
		names[i] = x->shname;
		i++;
	}
	shstrsec->size = nshstr;
	shstr = emalloc(nshstr);
	for(x = osecs; x != nil; x = x->next)
		memmove(shstr + x->shname, x->name, strlen(x->name)+1);

	/* the program headers, each only if it has something */
	memset(seg, 0, sizeof seg);
	for(i = 0; i < nseg; i++){
		seg[i].flags = segflags[i];
		seg[i].align = Pagesize;
	}
	for(x = osecs; x != nil; x = x->next){
		if(x->seg == Snone)
			continue;
		if(seg[x->seg].first == nil)
			seg[x->seg].first = x;
		seg[x->seg].last = x;
		if(x->align > seg[x->seg].align)
			seg[x->seg].align = x->align;
	}
	nph = 0;
	for(i = 0; i < nseg; i++)
		nph += seg[i].first != nil;

	/* file offsets (lld's assignFileOffsets) */
	off = Ehdrsize + nph*Phdrsize;
	for(x = osecs; x != nil; x = x->next){
		if(!(x->flags & SHF_ALLOC))
			continue;
		if(seg[x->seg].first == x)
			off = off + ((x->addr - off) & (seg[x->seg].align-1));
		else if(x->type != SHT_NOBITS)
			off = seg[x->seg].first->off + x->addr - seg[x->seg].first->addr;
		x->off = off;
		if(x->type != SHT_NOBITS)
			off += x->size;
	}
	for(x = osecs; x != nil; x = x->next){
		if(x->flags & SHF_ALLOC)
			continue;
		x->off = alignup(off, x->align);
		off = x->off + x->size;
	}
	shoff = alignup(off, 8);
	size = shoff + (nsec+1)*Shdrsize;
	buf = emalloc(size);

	/* the ELF header */
	h = buf;
	memmove(h, "\177ELF", 4);
	h[4] = 2;
	h[5] = 1;
	h[6] = 1;
	put16(h+16, ET_EXEC);
	put16(h+18, arch->machine);
	put32(h+20, 1);
	e = lookup(entry);
	put64(h+24, e != nil ? symva(e, 0) : 0);
	put64(h+32, Ehdrsize);
	put64(h+40, shoff);
	put32(h+48, 0);
	put16(h+52, Ehdrsize);
	put16(h+54, Phdrsize);
	put16(h+56, nph);
	put16(h+58, Shdrsize);
	put16(h+60, nsec+1);
	put16(h+62, shstrsec->index);

	p = buf + Ehdrsize;
	for(i = 0; i < nseg; i++){
		Osec *f, *l;

		f = seg[i].first;
		l = seg[i].last;
		if(f == nil)
			continue;
		put32(p, PT_LOAD);
		put32(p+4, seg[i].flags);
		put64(p+8, f->off);
		put64(p+16, f->addr);
		put64(p+24, f->addr);
		put64(p+32, l->off - f->off + (l->type != SHT_NOBITS ? l->size : 0));
		put64(p+40, l->addr + l->size - f->addr);
		put64(p+48, seg[i].align);
		p += Phdrsize;
	}

	for(x = osecs; x != nil; x = x->next){
		if(x->type == SHT_NOBITS)
			continue;
		if(x == symsec)
			writesyms(buf + x->off);
		else if(x == strsec)
			memmove(buf + x->off, strbuf, nstr);
		else if(x == shstrsec)
			memmove(buf + x->off, shstr, nshstr);
		else
			writesect(x, buf + x->off);
	}

	/* the section headers */
	p = buf + shoff + Shdrsize;
	for(x = osecs; x != nil; x = x->next, p += Shdrsize){
		put32(p, x->shname);
		put32(p+4, x->type);
		put64(p+8, x->flags);
		put64(p+16, x->addr);
		put64(p+24, x->off);
		put64(p+32, x->size);
		put32(p+40, x->link);
		put32(p+44, x->info);
		put64(p+48, x->align);
		put64(p+56, x->entsize);
	}
	*np = size;
	return buf;
}
