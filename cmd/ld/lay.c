/*
 * lay.c: what's kept and where it goes (ld.h). A program's section is
 * kept if _start's reaches it through relocations; in a mergeable one,
 * only the strings or constants something names (lld's --gc-sections).
 * The kernel (-k) keeps everything, as its link has no --gc-sections.
 * Kept sections go to the output sections of the layout, a program's
 * (abi.md, "Executables"; lib/libc/ARCH/user.ld, which the host's build
 * gives lld): code, then read-only data, from 0x400000, then on a new
 * page the data and the BSS, with etext, edata and end where the script
 * puts them; or the kernel's (kernel/ARCH/kernel.ld): code, read-only
 * data, data and BSS, and the symbol table, each part on its own page
 * and in its own segment, from 0xffffffff80000000. A section the layout
 * doesn't name is kept as itself after them if it isn't loaded (DWARF's),
 * and refused if it is. In each output section the mergeable inputs
 * alike in flags, entsize and alignment become one section where their
 * first was, each piece once, in 32 tables chosen by the top bits of its
 * xxh3, as lld's MergeNoTailSection makes them.
 */

#include "ld.h"

Osec	*osecs;
int	nseg;
int	segflags[Maxseg];

static Osec	**lastosec = &osecs;

enum {
	Maxpat	= 4,
	Maxdesc	= 4,
	Maxdiscard = 5,
};

/* a step of a layout's SECTIONS, in order */
enum {
	Lend,
	Lsec,		/* an output section */
	Lsym,		/* name = . */
	Lalign,		/* . = ALIGN(4096) */
	Lsize,		/* name = a - b */
};

typedef struct Step Step;
struct Step {
	int	op;
	char	*name;		/* the output section's, or the symbol's */
	char	*desc[Maxdesc][Maxpat];	/* Lsec: its input section descriptions, in order */
	int	seg;		/* Lsec: its segment, in PHDRS's order */
	char	*a;		/* Lsize */
	char	*b;
	Osec	*o;
	Sym	*sym;
};

typedef struct Layout Layout;
struct Layout {
	u64	base;
	int	gc;		/* only what _start reaches is kept */
	int	nseg;
	int	segflags[Maxseg];
	char	*discard[Maxdiscard];
	Step	*step;
};

/* lib/libc/ARCH/user.ld */
static Step userstep[] = {
	{.op = Lsec, .name = ".text", .desc = {{".text", ".text.*"}}, .seg = 0},
	{.op = Lsec, .name = ".rodata", .desc = {{".rodata", ".rodata.*"}}, .seg = 0},
	{.op = Lsym, .name = "etext"},
	{.op = Lalign},
	{.op = Lsec, .name = ".data", .desc = {{".data", ".data.*"}}, .seg = 1},
	{.op = Lsym, .name = "edata"},
	{.op = Lsec, .name = ".bss", .desc = {{".bss", ".bss.*", "COMMON"}}, .seg = 1},
	{.op = Lsym, .name = "end"},
	{.op = Lend},
};

static Layout user = {
	.base = Textbase,
	.gc = 1,
	.nseg = 2,
	.segflags = {PF_R|PF_X, PF_R|PF_W},
	.discard = {".comment", ".note", ".note.*", ".eh_frame", ".eh_frame_hdr"},
	.step = userstep,
};

/*
 * kernel/ARCH/kernel.ld: the same on both machines, but that AArch64's
 * code starts with the Linux Image's header (head.S's .text.head) and
 * its size is a symbol, which the header holds.
 */
static Step kamd64step[] = {
	{.op = Lsym, .name = "text"},
	{.op = Lsec, .name = ".text", .desc = {{".text", ".text.*"}}, .seg = 0},
	{.op = Lsym, .name = "etext"},
	{.op = Lalign},
	{.op = Lsec, .name = ".rodata", .desc = {{".rodata", ".rodata.*"}}, .seg = 1},
	{.op = Lsym, .name = "erodata"},
	{.op = Lalign},
	{.op = Lsec, .name = ".data", .desc = {{".data", ".data.*"}, {".limine_requests_start"}, {".limine_requests"}, {".limine_requests_end"}}, .seg = 2},
	{.op = Lsym, .name = "edata"},
	{.op = Lsec, .name = ".bss", .desc = {{".bss", ".bss.*", "COMMON"}}, .seg = 2},
	{.op = Lsym, .name = "end"},
	{.op = Lalign},
	{.op = Lsec, .name = ".syms", .desc = {{".syms"}}, .seg = 3},
	{.op = Lsym, .name = "esyms"},
	{.op = Lend},
};

static Step karm64step[] = {
	{.op = Lsym, .name = "text"},
	{.op = Lsec, .name = ".text", .desc = {{".text.head"}, {".text", ".text.*"}}, .seg = 0},
	{.op = Lsym, .name = "etext"},
	{.op = Lalign},
	{.op = Lsec, .name = ".rodata", .desc = {{".rodata", ".rodata.*"}}, .seg = 1},
	{.op = Lsym, .name = "erodata"},
	{.op = Lalign},
	{.op = Lsec, .name = ".data", .desc = {{".data", ".data.*"}, {".limine_requests_start"}, {".limine_requests"}, {".limine_requests_end"}}, .seg = 2},
	{.op = Lsym, .name = "edata"},
	{.op = Lsec, .name = ".bss", .desc = {{".bss", ".bss.*", "COMMON"}}, .seg = 2},
	{.op = Lsym, .name = "end"},
	{.op = Lalign},
	{.op = Lsec, .name = ".syms", .desc = {{".syms"}}, .seg = 3},
	{.op = Lsym, .name = "esyms"},
	{.op = Lsize, .name = "imagesize", .a = "esyms", .b = "text"},
	{.op = Lend},
};

static Layout kamd64 = {
	.base = Kernelbase,
	.nseg = 4,
	.segflags = {PF_R|PF_X, PF_R, PF_R|PF_W, PF_R},
	.discard = {".eh_frame*", ".note*", ".comment"},
	.step = kamd64step,
};

static Layout karm64 = {
	.base = Kernelbase,
	.nseg = 4,
	.segflags = {PF_R|PF_X, PF_R, PF_R|PF_W, PF_R},
	.discard = {".eh_frame*", ".note*", ".comment"},
	.step = karm64step,
};

static Layout	*layout;

static Isec	**queue;
static int	nqueue;
static int	capqueue;

/* a section pattern: a name, or a prefix and * */
static int
match(char *pat, char *name)
{
	int n;

	n = strlen(pat);
	if(n > 0 && pat[n-1] == '*')
		return strncmp(pat, name, n-1) == 0;
	return strcmp(pat, name) == 0;
}

/* which of a mergeable section's pieces holds a byte */
Piece*
pieceat(Isec *s, u64 off)
{
	int lo, hi, mid;

	if(!(s->flags & SHF_STRINGS)){
		if(off/s->entsize >= (u64)s->npiece)
			return &s->piece[s->npiece-1];
		return &s->piece[off/s->entsize];
	}
	lo = 0;
	hi = s->npiece;
	while(hi - lo > 1){
		mid = (lo+hi)/2;
		if(s->piece[mid].inoff <= off)
			lo = mid;
		else
			hi = mid;
	}
	return &s->piece[lo];
}

static void
enqueue(Isec *s, u64 off)
{
	/* a label just past the end is the last piece's */
	if(s->kind == Imerge && s->npiece > 0)
		pieceat(s, off)->live = 1;
	if(s->live)
		return;
	s->live = 1;
	if(nqueue == capqueue){
		capqueue = capqueue ? 2*capqueue : 256;
		queue = erealloc(queue, capqueue*sizeof queue[0]);
	}
	queue[nqueue++] = s;
}

/* what one relocation of a kept section keeps (lld's MarkLive::resolveReloc) */
static void
reach(Isec *s, Rela *r)
{
	Sym *sym;
	u64 off;

	sym = s->obj->sym[r->sym];
	if(sym == nil)
		return;
	sym->used = 1;
	if(sym->kind != Kdef || sym->sec == nil)
		return;
	off = sym->value;
	if(sym->local && sym->type == STT_SECTION){
		off += r->addend;
		if(sym->sec->kind == Imerge && off >= sym->sec->size)
			return;
	}
	enqueue(sym->sec, off);
}

static void
mark(void)
{
	Obj *o;
	Isec *s;
	Sym *sym;
	int i, j;

	for(o = objs; o != nil; o = o->next)
		for(i = 0; i < o->nsect; i++)
			if((s = o->sect[i]) != nil)
				s->live = !layout->gc || !(s->flags & SHF_ALLOC);
	sym = lookup(entry);
	if(sym == nil || sym->kind != Kdef)
		error("%s: undefined (the entry point)", entry);
	else if(sym->sec != nil)
		enqueue(sym->sec, sym->value);
	/* everything is kept: what any of it names is used */
	if(!layout->gc)
		for(o = objs; o != nil; o = o->next)
			for(i = 0; i < o->nsect; i++)
				if((s = o->sect[i]) != nil && (s->flags & SHF_ALLOC))
					for(j = 0; j < s->nrel; j++)
						reach(s, &s->rel[j]);
	while(nqueue > 0){
		s = queue[--nqueue];
		for(i = 0; i < s->nrel; i++)
			reach(s, &s->rel[i]);
	}
}

/* cut a mergeable section into its pieces, each hashed as lld hashes it */
static void
split(Isec *s)
{
	u64 off, n, len, k;
	int cap;
	uchar *p;
	Piece *pc;
	u64 h;

	cap = 16;
	s->piece = emalloc(cap*sizeof s->piece[0]);
	if(s->flags & SHF_STRINGS){
		for(k = 0; k < s->entsize; k++)
			if(s->data[s->size-s->entsize+k] != 0){
				error("%s: %s: a string not ended", s->obj->name, s->name);
				s->npiece = 0;
				return;
			}
	}
	for(off = 0; off < s->size; off += n){
		p = s->data + off;
		if(s->flags & SHF_STRINGS){
			/* to the first entsize-wide zero */
			for(len = 0; off+len < s->size; len += s->entsize){
				for(k = 0; k < s->entsize; k++)
					if(p[len+k] != 0)
						break;
				if(k == s->entsize)
					break;
			}
			n = len + s->entsize;
			h = xxh3(p, len);
		}else{
			n = s->entsize;
			h = xxh3(p, n);
		}
		if(s->npiece == cap){
			cap *= 2;
			s->piece = erealloc(s->piece, cap*sizeof s->piece[0]);
		}
		pc = &s->piece[s->npiece++];
		memset(pc, 0, sizeof *pc);
		pc->inoff = off;
		pc->hash = (u32)h >> 1;
		pc->full = h;
		pc->live = !layout->gc || !(s->flags & SHF_ALLOC);
	}
}

/* a piece's bytes: to the next piece */
static uchar*
piecedata(Isec *s, int i, u32 *len)
{
	u32 e;

	e = i+1 < s->npiece ? s->piece[i+1].inoff : s->size;
	*len = e - s->piece[i].inoff;
	return s->data + s->piece[i].inoff;
}

/* StringTableBuilder's RAW add: an offset for the bytes, the same one if they've been added */
static u64
shardadd(Shard *t, uchar *p, u32 len, u64 full, u64 align)
{
	u32 i, k, *ns, nn;

	if(2*(t->nent+1) > t->nslot){
		nn = t->nslot ? 2*t->nslot : 64;
		ns = emalloc(nn*sizeof ns[0]);
		for(k = 0; k < t->nent; k++){
			i = t->ent[k].full & (nn-1);
			while(ns[i] != 0)
				i = (i+1) & (nn-1);
			ns[i] = k+1;
		}
		free(t->slot);
		t->slot = ns;
		t->nslot = nn;
	}
	i = full & (t->nslot-1);
	for(; t->slot[i] != 0; i = (i+1) & (t->nslot-1)){
		k = t->slot[i]-1;
		if(t->ent[k].full == full && t->ent[k].len == len && memcmp(t->ent[k].p, p, len) == 0)
			return t->ent[k].off;
	}
	if(t->nent == t->capent){
		t->capent = t->capent ? 2*t->capent : 16;
		t->ent = erealloc(t->ent, t->capent*sizeof t->ent[0]);
	}
	k = t->nent++;
	t->ent[k].p = p;
	t->ent[k].len = len;
	t->ent[k].full = full;
	t->ent[k].off = (t->size + align-1) & ~(align-1);
	t->size = t->ent[k].off + len;
	t->slot[i] = k+1;
	return t->ent[k].off;
}

/* MergeNoTailSection::finalizeContents */
static void
mergelay(Isec *m)
{
	int i, j, sh;
	Isec *s;
	u32 len;
	uchar *p;
	u64 off;

	for(i = 0; i < m->nin; i++){
		s = m->in[i];
		for(j = 0; j < s->npiece; j++){
			if(!s->piece[j].live)
				continue;
			sh = s->piece[j].hash >> 26;
			p = piecedata(s, j, &len);
			s->piece[j].outoff = shardadd(&m->shard[sh], p, len, s->piece[j].full, m->align);
		}
	}
	off = 0;
	for(i = 0; i < Nshard; i++){
		if(m->shard[i].size > 0)
			off = (off + m->align-1) & ~(m->align-1);
		m->shardoff[i] = off;
		off += m->shard[i].size;
	}
	m->size = off;
	for(i = 0; i < m->nin; i++){
		s = m->in[i];
		for(j = 0; j < s->npiece; j++)
			if(s->piece[j].live)
				s->piece[j].outoff += m->shardoff[s->piece[j].hash >> 26];
	}
}

static Osec*
newosec(char *name, int seg)
{
	Osec *o;

	o = emalloc(sizeof *o);
	o->name = name;
	o->seg = seg;
	o->align = 1;
	return o;
}

static void
addisec(Osec *o, Isec *s)
{
	if(o->nisec == o->capisec){
		o->capisec = o->capisec ? 2*o->capisec : 16;
		o->isec = erealloc(o->isec, o->capisec*sizeof o->isec[0]);
	}
	o->isec[o->nisec++] = s;
	s->out = o;
}

/* OutputSection::commitSection: its type, flags, entsize and alignment from what's in it */
static void
commit(Osec *o, Isec *s)
{
	if(o->type != s->type){
		if(!o->hasin)
			o->type = s->type;
		else if((o->type == SHT_PROGBITS || o->type == SHT_NOBITS) && (s->type == SHT_PROGBITS || s->type == SHT_NOBITS))
			o->type = SHT_PROGBITS;
		else
			error("%s: %s: a section of another type than %s's", s->obj != nil ? s->obj->name : "ld", s->name, o->name);
	}
	if(!o->hasin){
		o->hasin = 1;
		o->entsize = s->entsize;
		o->flags = s->flags;
	}
	o->flags |= s->flags;
	if(s->align > o->align)
		o->align = s->align;
	if(o->entsize != s->entsize)
		o->entsize = 0;
}

/* OutputSection::finalizeInputSections: the mergeable inputs into merged sections where their first was */
static void
finalize(Osec *o)
{
	Isec **in, *s, *m, **merged;
	int i, j, n, nm;

	in = o->isec;
	n = o->nisec;
	o->isec = nil;
	o->nisec = o->capisec = 0;
	merged = emalloc((n+1)*sizeof merged[0]);
	nm = 0;
	for(i = 0; i < n; i++){
		s = in[i];
		if(s->kind != Imerge){
			addisec(o, s);
			continue;
		}
		for(j = 0; j < nm; j++){
			m = merged[j];
			if(m->flags == s->flags && m->entsize == s->entsize && (m->align == s->align || !(m->flags & SHF_STRINGS)))
				break;
		}
		if(j == nm){
			m = emalloc(sizeof *m);
			m->name = s->name;
			m->kind = Isynth;
			m->type = s->type;
			m->flags = s->flags;
			m->entsize = s->entsize;
			m->align = s->align;
			m->live = 1;
			merged[nm++] = m;
			addisec(o, m);
		}
		if(m->nin == m->capin){
			m->capin = m->capin ? 2*m->capin : 16;
			m->in = erealloc(m->in, m->capin*sizeof m->in[0]);
		}
		m->in[m->nin++] = s;
		if(s->align > m->align)
			m->align = s->align;
		s->merged = m;
		s->out = o;
	}
	for(i = 0; i < o->nisec; i++)
		commit(o, o->isec[i]);
	for(j = 0; j < nm; j++)
		mergelay(merged[j]);
	free(merged);
	free(in);
}

/* the layout's input section description a section is for: the first whose pattern it matches; -1 if none */
static int
descof(Isec *s)
{
	Step *st;
	int k, d, p;

	for(k = 0; layout->step[k].op != Lend; k++){
		st = &layout->step[k];
		if(st->op != Lsec)
			continue;
		for(d = 0; d < Maxdesc && st->desc[d][0] != nil; d++)
			for(p = 0; p < Maxpat && st->desc[d][p] != nil; p++)
				if(match(st->desc[d][p], s->name))
					return k*Maxdesc + d;
	}
	return -1;
}

/* each kept section to its output section, by the layout's descriptions in order, then the rest as themselves */
static void
assign(void)
{
	Obj *o;
	Isec *s;
	Osec *x;
	Step *st;
	int i, k, d, n;

	for(st = layout->step; st->op != Lend; st++)
		if(st->op == Lsec)
			st->o = newosec(st->name, st->seg);
	for(o = objs; o != nil; o = o->next)
		for(i = 0; i < o->nsect; i++){
			s = o->sect[i];
			if(s == nil || !s->live)
				continue;
			/*
			 * /DISCARD/'s: not kept, so its symbols are dropped too (lld's
			 * discard); but lld takes .eh_frame aside before the script is
			 * read, so its symbols stay, absolute and 0
			 */
			for(d = 0; d < Maxdiscard && layout->discard[d] != nil; d++)
				if(match(layout->discard[d], s->name)){
					s->discard = 1;
					s->live = 0;
					s->eh = strcmp(s->name, ".eh_frame") == 0;
					break;
				}
			if(s->discard)
				continue;
			s->desc = descof(s);
			if(s->desc < 0 && (s->flags & SHF_ALLOC))
				error("%s: %s: a section Torch's layout has no place for", o->name, s->name);
		}
	/* in an output section, each description's sections in turn, each in the order read */
	for(k = 0; layout->step[k].op != Lend; k++){
		st = &layout->step[k];
		if(st->op != Lsec)
			continue;
		for(d = 0; d < Maxdesc && st->desc[d][0] != nil; d++){
			n = k*Maxdesc + d;
			for(o = objs; o != nil; o = o->next)
				for(i = 0; i < o->nsect; i++){
					s = o->sect[i];
					if(s != nil && s->live && s->desc == n)
						addisec(st->o, s);
				}
		}
	}
	/* the script's sections in order, each kept only if something went in it */
	for(st = layout->step; st->op != Lend; st++){
		if(st->op != Lsec)
			continue;
		x = st->o;
		if(x->nisec == 0){
			st->o = nil;
			continue;
		}
		*lastosec = x;
		lastosec = &x->next;
	}
	/* then the orphans, as first met (lld's addOrphanSections, its non-allocated ones last) */
	for(o = objs; o != nil; o = o->next)
		for(i = 0; i < o->nsect; i++){
			s = o->sect[i];
			if(s == nil || !s->live || s->out != nil || (s->flags & SHF_ALLOC))
				continue;
			for(x = osecs; x != nil; x = x->next)
				if(x->seg == Snone && strcmp(x->name, s->name) == 0)
					break;
			if(x == nil){
				x = newosec(s->name, Snone);
				*lastosec = x;
				lastosec = &x->next;
			}
			addisec(x, s);
		}
	for(x = osecs; x != nil; x = x->next)
		finalize(x);
}

static u64
alignup(u64 v, u64 a)
{
	return (v + a-1) & ~(a-1);
}

/* LinkerScript::assignOffsets for one output section, from dot */
static u64
place(Osec *o, u64 dot)
{
	u64 d;
	int i;

	if(!(o->flags & SHF_ALLOC))
		dot = 0;
	d = alignup(dot, o->align);
	o->addr = d;
	for(i = 0; i < o->nisec; i++){
		d = alignup(d, o->isec[i]->align);
		o->isec[i]->off = d - o->addr;
		d += o->isec[i]->size;
	}
	o->size = d - o->addr;
	return d;
}

/* a symbol the layout defines: global, as user.ld's, replacing whatever an object defined */
static Sym*
scriptsym(char *name)
{
	Sym *s;

	s = insert(name);
	s->kind = Kdef;
	s->file = nil;
	s->type = STT_NOTYPE;
	s->bind = STB_GLOBAL;
	s->other &= 3;
	s->sec = nil;
	s->value = 0;
	s->size = 0;
	s->usedobj = 1;
	s->script = 1;
	return s;
}

/* name = .: in the last output section; before the first, absolute until the first is placed (lay) */
static void
setsym(Sym *s, Osec *last, u64 dot)
{
	s->osec = last;
	s->value = last != nil ? dot - last->addr : dot;
}

/* symbols in sections not kept are undefined now (lld's demoteDefined) */
static void
demote(void)
{
	Obj *o;
	Sym *s;
	int i;

	for(o = objs; o != nil; o = o->next)
		for(i = 0; i < o->firstglobal; i++){
			s = o->sym[i];
			if(s->kind == Kdef && s->sec != nil && !s->sec->live && !s->sec->eh)
				s->discarded = 1;
		}
	for(i = 0; i < nsymtab; i++){
		s = symtab[i];
		if(s->kind == Kdef && s->sec != nil && !s->sec->live && !s->sec->eh)
			s->discarded = 1;
	}
}

void
lay(void)
{
	Obj *o;
	Osec *x, *last;
	Step *st;
	u64 dot;
	int i;

	layout = &user;
	if(kernel)
		layout = arch == &arm64 ? &karm64 : &kamd64;
	nseg = layout->nseg;
	for(i = 0; i < nseg; i++)
		segflags[i] = layout->segflags[i];
	for(o = objs; o != nil; o = o->next)
		for(i = 0; i < o->nsect; i++)
			if(o->sect[i] != nil && o->sect[i]->kind == Imerge)
				split(o->sect[i]);
	for(st = layout->step; st->op != Lend; st++)
		if(st->op == Lsym || st->op == Lsize)
			st->sym = scriptsym(st->name);
	mark();
	if(nerrors())
		return;
	assign();
	if(nerrors())
		return;
	demote();
	/* the script, from its first address */
	dot = layout->base;
	last = nil;
	for(st = layout->step; st->op != Lend; st++)
		switch(st->op){
		case Lsec:
			if(st->o != nil){
				dot = place(st->o, dot);
				last = st->o;
			}
			break;
		case Lsym:
			setsym(st->sym, last, dot);
			break;
		case Lalign:
			dot = alignup(dot, Pagesize);
			break;
		case Lsize:
			/* absolute, as lld makes the difference of two sections' addresses */
			st->sym->osec = nil;
			st->sym->value = symva(lookup(st->a), 0) - symva(lookup(st->b), 0);
			break;
		}
	/* what was assigned before the first output section is in it (lld's aether is section 1) */
	for(st = layout->step; st->op != Lend; st++)
		if(st->op == Lsym && st->sym->osec == nil && osecs != nil){
			st->sym->osec = osecs;
			st->sym->value -= osecs->addr;
		}
	for(x = osecs; x != nil; x = x->next)
		if(x->seg == Snone)
			place(x, 0);
}

/* the address of an input section's byte, through its merged section's pieces if it has them */
u64
secva(Isec *s, u64 off)
{
	Piece *p;
	Isec *m;

	if(s->kind == Imerge){
		m = s->merged;
		p = pieceat(s, off);
		return m->out->addr + m->off + p->outoff + (off - p->inoff);
	}
	return s->out->addr + s->off + off;
}

/* lld's getSymVA: the caller adds the addend; a section's symbol takes it into the merged offset */
u64
symva(Sym *s, vlong addend)
{
	u64 off, va;

	if(s->kind != Kdef || s->discarded)
		return 0;
	if(s->osec != nil)
		return s->osec->addr + s->value;
	if(s->sec == nil)
		return s->value;
	if(s->sec->eh)
		return 0;
	off = s->value;
	if(s->local && s->type == STT_SECTION){
		off += addend;
		if(s->sec->kind == Imerge && off >= s->sec->size){
			if(off > s->sec->size)
				error("%s: %s: an offset 0x%llx outside it", s->sec->obj->name, s->sec->name, (unsigned long long)off);
			return 0;
		}
	}
	va = secva(s->sec, off);
	if(s->local && s->type == STT_SECTION)
		va -= addend;
	return va;
}

/* the output section a defined symbol is in, nil if it's absolute */
Osec*
symosec(Sym *s)
{
	if(s->osec != nil)
		return s->osec;
	if(s->sec == nil || s->sec->eh)
		return nil;
	return s->sec->out;
}
