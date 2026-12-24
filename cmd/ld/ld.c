/*
 * ld.c: the linker's reading of its inputs (ld.h). Files are read in
 * the order given; an archive's members become lazy objects, each of
 * whose defined symbols goes in the table as it's met, and a member is
 * read the moment something wants a symbol it defines, its own wants
 * then read in turn: lld's order, which is the order of the objects'
 * sections in the output and of the symbols in its symbol table. A new
 * object's globals all go in the table first, then its definitions are
 * resolved, then its references.
 */

#include "ld.h"

enum {
	Nhash	= 8192,
	Maxerr	= 20,
	Maxlib	= 32,
	Maxwrap	= 16,
};

enum {
	Kplace = Klazy+1,	/* in the table but neither defined nor wanted yet */
};

Arch	*arch;
Obj	*objs;
Sym	**symtab;
int	nsymtab;
char	*entry = "_start";
int	strip;		/* -s: no debugging sections, no symbol table (lld's --strip-all) */
int	kernel;		/* -k: the kernel's layout (kernel/ARCH/kernel.ld), everything kept */

static Obj	**lastobj = &objs;
static int	capsymtab;
static int	*hash;		/* index into symtab, +1 */
static char	**hashname;
static int	nhash;
static int	nerr;
static char	*libdir[Maxlib];
static int	nlibdir;
static char	*wrap[Maxwrap];
static int	nwrap;
static Obj	**files;	/* in the order given, archives' members in theirs */
static int	nfiles;
static int	capfiles;

void
fatal(char *fmt, ...)
{
	va_list arg;
	char buf[512];

	va_start(arg, fmt);
	vsnprint(buf, sizeof buf, fmt, arg);
	va_end(arg);
	fprint(2, "ld: %s\n", buf);
	exits("error");
}

void
error(char *fmt, ...)
{
	va_list arg;
	char buf[512];

	va_start(arg, fmt);
	vsnprint(buf, sizeof buf, fmt, arg);
	va_end(arg);
	fprint(2, "ld: %s\n", buf);
	if(++nerr >= Maxerr)
		fatal("too many errors");
}

int
nerrors(void)
{
	return nerr;
}

void*
emalloc(usize n)
{
	void *p;

	p = malloc(n);
	if(p == nil)
		fatal("out of memory");
	memset(p, 0, n);
	return p;
}

void*
erealloc(void *p, usize n)
{
	p = realloc(p, n);
	if(p == nil)
		fatal("out of memory");
	return p;
}

char*
estrdup(char *s)
{
	char *t;

	t = emalloc(strlen(s)+1);
	strcpy(t, s);
	return t;
}

u16
get16(uchar *p)
{
	return p[0] | p[1]<<8;
}

u32
get32(uchar *p)
{
	return p[0] | p[1]<<8 | p[2]<<16 | (u32)p[3]<<24;
}

u64
get64(uchar *p)
{
	return get32(p) | (u64)get32(p+4)<<32;
}

void
put16(uchar *p, u16 v)
{
	p[0] = v;
	p[1] = v>>8;
}

void
put32(uchar *p, u32 v)
{
	p[0] = v;
	p[1] = v>>8;
	p[2] = v>>16;
	p[3] = v>>24;
}

void
put64(uchar *p, u64 v)
{
	put32(p, v);
	put32(p+4, v>>32);
}

/* where in an object a section's byte is, for a message */
char*
where(Isec *s, u64 off)
{
	return smprint("%s:(%s+0x%llx)", s->obj != nil ? s->obj->name : "ld", s->name, (unsigned long long)off);
}

/*
 * The table: names to symbols, in the order first seen. --wrap changes
 * which symbol a name means, so the hash keeps the name it was made for.
 */
static u32
strhash(char *s)
{
	u32 h;

	h = 2166136261U;
	for(; *s; s++)
		h = (h ^ (uchar)*s) * 16777619U;
	return h;
}

static int*
slot(char *name)
{
	u32 i;

	i = strhash(name) & (nhash-1);
	while(hash[i] != 0 && strcmp(hashname[i], name) != 0)
		i = (i+1) & (nhash-1);
	return &hash[i];
}

static void
grow(void)
{
	int *oh, i, on, *p;
	char **onm;

	oh = hash;
	onm = hashname;
	on = nhash;
	nhash = on ? on*2 : Nhash;
	hash = emalloc(nhash*sizeof hash[0]);
	hashname = emalloc(nhash*sizeof hashname[0]);
	for(i = 0; i < on; i++)
		if(oh[i] != 0){
			p = slot(onm[i]);
			*p = oh[i];
			hashname[p-hash] = onm[i];
		}
	free(oh);
	free(onm);
}

Sym*
lookup(char *name)
{
	int *p;

	if(nhash == 0)
		return nil;
	p = slot(name);
	return *p ? symtab[*p-1] : nil;
}

Sym*
insert(char *name)
{
	int *p;
	Sym *s;

	if(2*(nsymtab+1) > nhash)
		grow();
	p = slot(name);
	if(*p)
		return symtab[*p-1];
	s = emalloc(sizeof *s);
	s->name = name;
	s->kind = Kplace;
	if(nsymtab == capsymtab){
		capsymtab = capsymtab ? 2*capsymtab : 1024;
		symtab = erealloc(symtab, capsymtab*sizeof symtab[0]);
	}
	symtab[nsymtab++] = s;
	*p = nsymtab;
	hashname[p-hash] = name;
	return s;
}

static void
mergevis(Sym *s, int other)
{
	int v, ov;

	ov = other & 3;
	if(ov == STV_DEFAULT)
		return;
	v = s->other & 3;
	s->other = (s->other & ~3) | (v == STV_DEFAULT ? ov : v < ov ? v : ov);
}

/* lld's Symbol::overwrite: the new kind, file, type and binding, the visibility merged */
static void
overwrite(Sym *s, int kind, Obj *f, int bind, int type, int other)
{
	s->kind = kind;
	s->file = f;
	s->type = type;
	s->bind = bind;
	s->other = (other & ~3) | (s->other & 3);
}

uchar*
shdr(Obj *o, int i)
{
	return o->shdr + i*Shdrsize;
}

static void	parse(Obj*);

static void
extract(Sym *s)
{
	Obj *o;

	o = s->file;
	o->lazy = 0;
	parse(o);
}

/* an object's reference to a symbol (lld's resolve(Undefined)) */
static void
resolveundef(Sym *s, Obj *f, int bind, int type, int other)
{
	mergevis(s, other);
	if(s->kind == Kplace){
		overwrite(s, Kundef, f, bind, type, other);
		return;
	}
	if(s->kind == Klazy){
		/* a weak reference reads no member */
		if(bind == STB_WEAK){
			s->bind = STB_WEAK;
			s->type = type;
			return;
		}
		extract(s);
		return;
	}
	if(s->kind == Kundef)
		if(bind != STB_WEAK || !s->referenced)
			s->bind = bind;
}

/* an object's definition (lld's resolve(Defined)): a global's replaces a weak one's; two globals' are an error */
static void
resolvedef(Sym *s, Obj *f, int bind, int type, int other, u64 value, u64 size, Isec *sec)
{
	mergevis(s, other);
	if(s->kind == Kdef){
		if(s->bind != STB_WEAK && bind != STB_WEAK)
			error("%s: defined twice: in %s and in %s", s->name,
				s->file != nil ? s->file->name : "ld", f->name);
		if(s->bind == STB_GLOBAL || bind != STB_GLOBAL)
			return;
	}
	overwrite(s, Kdef, f, bind, type, other);
	s->value = value;
	s->size = size;
	s->sec = sec;
	s->osec = nil;
	s->script = 0;
}

/* a member's definition, met before it's read (lld's resolve(LazySymbol)) */
static void
resolvelazy(Sym *s, Obj *f)
{
	int type;

	if(s->kind == Kplace){
		overwrite(s, Klazy, f, STB_GLOBAL, STT_NOTYPE, 0);
		return;
	}
	if(s->kind != Kundef)
		return;
	if(s->bind == STB_WEAK){
		type = s->type;
		overwrite(s, Klazy, f, STB_GLOBAL, STT_NOTYPE, 0);
		s->type = type;
		s->bind = STB_WEAK;
		return;
	}
	s->file = f;
	extract(s);
}

static void
badobj(Obj *o, char *what)
{
	fatal("%s: %s", o->name, what);
}

/* the section headers, the symbol table and its strings */
static void
readelf(Obj *o)
{
	uchar *h, *sh;
	u64 shoff;
	int i, shstrndx;

	h = o->data;
	if(o->size < Ehdrsize || memcmp(h, "\177ELF", 4) != 0)
		badobj(o, "not an ELF object");
	if(h[4] != 2 || h[5] != 1)
		badobj(o, "not ELF64 little-endian");
	if(get16(h+16) != ET_REL)
		badobj(o, "not a relocatable object");
	o->machine = get16(h+18);
	shoff = get64(h+0x28);
	o->nsect = get16(h+0x3c);
	shstrndx = get16(h+0x3e);
	if(shoff > o->size || o->nsect*(u64)Shdrsize > o->size - shoff || shstrndx >= o->nsect)
		badobj(o, "its section headers are outside it");
	o->shdr = h + shoff;
	for(i = 0; i < o->nsect; i++){
		sh = shdr(o, i);
		if(get32(sh+4) != SHT_NOBITS && (get64(sh+0x18) > o->size || get64(sh+0x20) > o->size - get64(sh+0x18)))
			badobj(o, "a section is outside it");
	}
	o->shstr = (char*)h + get64(shdr(o, shstrndx)+0x18);
	for(i = 0; i < o->nsect; i++){
		sh = shdr(o, i);
		if(get32(sh+4) == SHT_SYMTAB){
			o->symtab = h + get64(sh+0x18);
			o->nsym = get64(sh+0x20) / Symsize;
			o->firstglobal = get32(sh+0x2c);
			if(get32(sh+0x28) >= (u32)o->nsect)
				badobj(o, "its symbol table has no strings");
			o->strtab = (char*)h + get64(shdr(o, get32(sh+0x28))+0x18);
			o->strsize = get64(shdr(o, get32(sh+0x28))+0x20);
			break;
		}
	}
	if(o->firstglobal > o->nsym)
		badobj(o, "its symbol table's locals are more than its symbols");
	o->sym = emalloc((o->nsym+1)*sizeof o->sym[0]);
	if(arch == nil){
		if(o->machine == EM_X86_64)
			arch = &amd64;
		else if(o->machine == EM_AARCH64)
			arch = &arm64;
		else
			badobj(o, "not for a machine this knows");
	}else if(o->machine != arch->machine)
		badobj(o, smprint("for another machine than %s", arch->name));
}

static char*
symname(Obj *o, uchar *es)
{
	u32 n;

	n = get32(es);
	if(n >= o->strsize)
		badobj(o, "a symbol's name is outside its strings");
	return o->strtab + n;
}

/* the sections the output can hold, each with its relocations */
static void
sections(Obj *o)
{
	uchar *sh;
	Isec *s;
	int i, t, n, k;
	u32 type;
	u64 flags;
	char *name;

	o->sect = emalloc((o->nsect+1)*sizeof o->sect[0]);
	for(i = 1; i < o->nsect; i++){
		sh = shdr(o, i);
		type = get32(sh+4);
		flags = get64(sh+8);
		name = o->shstr + get32(sh);
		switch(type){
		case SHT_NULL:
		case SHT_SYMTAB:
		case SHT_STRTAB:
		case SHT_RELA:
		case SHT_REL:
			continue;
		case SHT_GROUP:
			badobj(o, "section groups (COMDAT): not yet");
		}
		if(flags & SHF_EXCLUDE)
			continue;
		if(strcmp(name, ".note.GNU-stack") == 0)
			continue;
		if(strip && !(flags & SHF_ALLOC) && strncmp(name, ".debug", 6) == 0)
			continue;
		if(flags & SHF_TLS)
			badobj(o, "thread-local storage: Torch's programs have none (abi.md)");
		s = emalloc(sizeof *s);
		s->name = name;
		s->obj = o;
		s->index = i;
		s->type = type;
		s->flags = flags;
		s->align = get64(sh+0x30);
		if(s->align == 0)
			s->align = 1;
		s->entsize = get64(sh+0x38);
		s->size = get64(sh+0x20);
		if(type != SHT_NOBITS)
			s->data = o->data + get64(sh+0x18);
		s->live = 1;
		/* lld's shouldMerge: SHF_MERGE with an entsize and something in it */
		if((flags & SHF_MERGE) && s->size != 0 && s->entsize != 0){
			if(s->size % s->entsize)
				badobj(o, smprint("%s: a mergeable section's size is not a multiple of its entsize", name));
			if(flags & SHF_WRITE)
				badobj(o, smprint("%s: a writable mergeable section", name));
			s->kind = Imerge;
		}
		o->sect[i] = s;
	}
	for(i = 1; i < o->nsect; i++){
		sh = shdr(o, i);
		type = get32(sh+4);
		if(type == SHT_REL)
			badobj(o, "SHT_REL relocations: not ELF64's way");
		if(type != SHT_RELA)
			continue;
		t = get32(sh+0x2c);
		if(t <= 0 || t >= o->nsect)
			badobj(o, "relocations for no section");
		s = o->sect[t];
		if(s == nil)
			continue;
		n = get64(sh+0x20) / Relasize;
		s->rel = emalloc((n+1)*sizeof s->rel[0]);
		s->nrel = n;
		for(k = 0; k < n; k++){
			uchar *r;

			r = o->data + get64(sh+0x18) + k*Relasize;
			s->rel[k].off = get64(r);
			s->rel[k].type = get32(r+8);
			s->rel[k].sym = get32(r+12);
			s->rel[k].addend = get64(r+16);
			if(s->rel[k].sym >= (u32)o->nsym)
				badobj(o, "a relocation names no symbol");
			if(s->type != SHT_NOBITS && s->rel[k].off >= s->size)
				badobj(o, "a relocation outside its section");
		}
	}
}

/* the object's own symbols (lld's initSectionsAndLocalSyms) */
static void
locals(Obj *o)
{
	uchar *es;
	Sym *s;
	int i, shn;

	for(i = 0; i < o->firstglobal; i++){
		es = o->symtab + i*Symsize;
		s = emalloc(sizeof *s);
		s->name = symname(o, es);
		s->local = 1;
		s->bind = STB_LOCAL;
		s->type = es[4] & 15;
		s->other = es[5];
		s->value = get64(es+8);
		s->size = get64(es+16);
		s->file = o;
		s->usedobj = 1;
		if((es[4]>>4) != STB_LOCAL)
			badobj(o, "a global symbol among its locals");
		shn = get16(es+6);
		if(shn >= SHN_LORESERVE)
			shn = 0;
		else if(shn >= o->nsect)
			badobj(o, "a symbol in no section");
		if(get16(es+6) == SHN_UNDEF)
			s->kind = Kundef;
		else{
			s->kind = Kdef;
			s->sec = o->sect[shn];
		}
		o->sym[i] = s;
	}
}

/* read an object: its sections, then its globals into the table and resolved (lld's initializeSymbols) */
static void
parse(Obj *o)
{
	uchar *es;
	Sym *s;
	int i, shn, *undef, nundef;

	*lastobj = o;
	lastobj = &o->next;
	sections(o);
	locals(o);
	for(i = o->firstglobal; i < o->nsym; i++)
		if(o->sym[i] == nil)
			o->sym[i] = insert(symname(o, o->symtab + i*Symsize));
	undef = emalloc((o->nsym+1)*sizeof undef[0]);
	nundef = 0;
	for(i = o->firstglobal; i < o->nsym; i++){
		es = o->symtab + i*Symsize;
		shn = get16(es+6);
		s = o->sym[i];
		if((es[4]>>4) != STB_GLOBAL && (es[4]>>4) != STB_WEAK)
			badobj(o, smprint("%s: a binding this doesn't know", s->name));
		if(shn == SHN_UNDEF){
			undef[nundef++] = i;
			continue;
		}
		s->usedobj = 1;
		if(shn == SHN_COMMON)
			badobj(o, smprint("%s: common symbols: not yet", s->name));
		if(shn >= SHN_LORESERVE && shn != SHN_ABS)
			badobj(o, smprint("%s: in a section this doesn't know", s->name));
		if(shn != SHN_ABS && shn >= o->nsect)
			badobj(o, smprint("%s: in no section", s->name));
		resolvedef(s, o, es[4]>>4, es[4]&15, es[5], get64(es+8), get64(es+16),
			shn == SHN_ABS ? nil : o->sect[shn]);
	}
	for(i = 0; i < nundef; i++){
		es = o->symtab + undef[i]*Symsize;
		s = o->sym[undef[i]];
		resolveundef(s, o, es[4]>>4, es[4]&15, es[5]);
		s->usedobj = 1;
		s->referenced = 1;
	}
	free(undef);
}

/* a member met in its archive: its definitions in the table (lld's parseLazy) */
static void
parselazy(Obj *o)
{
	uchar *es;
	int i;

	for(i = o->firstglobal; i < o->nsym; i++){
		es = o->symtab + i*Symsize;
		if(get16(es+6) == SHN_UNDEF)
			continue;
		o->sym[i] = insert(symname(o, es));
		resolvelazy(o->sym[i], o);
		if(!o->lazy)
			break;
	}
}

static uchar*
readfile(char *name, usize *np)
{
	int fd;
	long n;
	usize len, cap;
	uchar *p;

	fd = open(name, OREAD);
	if(fd < 0)
		fatal("can't open %s: %r", name);
	cap = 65536;
	p = emalloc(cap);
	len = 0;
	for(;;){
		if(len == cap){
			cap *= 2;
			p = erealloc(p, cap);
		}
		n = read(fd, p+len, cap-len);
		if(n < 0)
			fatal("can't read %s: %r", name);
		if(n == 0)
			break;
		len += n;
	}
	close(fd);
	*np = len;
	return p;
}

static void
addfile(Obj *o)
{
	if(nfiles == capfiles){
		capfiles = capfiles ? 2*capfiles : 64;
		files = erealloc(files, capfiles*sizeof files[0]);
	}
	files[nfiles++] = o;
}

static Obj*
newobj(char *name, uchar *data, usize size, int lazy)
{
	Obj *o;

	o = emalloc(sizeof *o);
	o->name = name;
	o->data = data;
	o->size = size;
	o->lazy = lazy;
	readelf(o);
	return o;
}

static long
decnum(uchar *p, int n)
{
	long v;
	int i;

	v = 0;
	for(i = 0; i < n && p[i] >= '0' && p[i] <= '9'; i++)
		v = v*10 + p[i]-'0';
	return v;
}

/* an archive (GNU's format, as llvm-ar writes it): each object a lazy member, in order */
static void
archive(char *file, uchar *data, usize size)
{
	usize off, n;
	uchar *h;
	char *longnames, *name, *e;
	usize nlong;
	int k;

	longnames = nil;
	nlong = 0;
	off = 8;
	while(off + 60 <= size){
		h = data + off;
		if(h[58] != '`' || h[59] != '\n')
			fatal("%s: not an archive this knows", file);
		n = decnum(h+48, 10);
		if(n > size - off - 60)
			fatal("%s: a member runs past its end", file);
		if(memcmp(h, "// ", 3) == 0){
			longnames = (char*)h+60;
			nlong = n;
		}else if(memcmp(h, "/ ", 2) != 0 && memcmp(h, "/SYM64/", 7) != 0){
			if(h[0] == '/' && longnames != nil){
				k = decnum(h+1, 15);
				if((usize)k >= nlong)
					fatal("%s: a member's name is outside its names", file);
				name = estrdup(longnames+k);
			}else{
				name = emalloc(17);
				memmove(name, h, 16);
			}
			e = strchr(name, '/');
			if(e == nil)
				e = strchr(name, '\n');
			if(e != nil)
				*e = 0;
			for(k = strlen(name); k > 0 && name[k-1] == ' '; k--)
				name[k-1] = 0;
			if(n >= 4 && memcmp(h+60, "\177ELF", 4) == 0)
				addfile(newobj(smprint("%s(%s)", file, name), h+60, n, 1));
		}
		off += 60 + n + (n & 1);
	}
}

static void
input(char *file)
{
	uchar *data;
	usize n;

	data = readfile(file, &n);
	if(n >= 8 && memcmp(data, "!<arch>\n", 8) == 0)
		archive(file, data, n);
	else
		addfile(newobj(file, data, n, 0));
}

/* -lname: libname.a in each -L directory, then in /$objtype/lib, $objtype the objects' machine */
static void
library(char *name)
{
	char *p, *objtype;
	int i, fd;

	for(i = 0; i <= nlibdir; i++){
		if(i < nlibdir)
			p = smprint("%s/lib%s.a", libdir[i], name);
		else{
			objtype = arch != nil ? arch->name : Objtype;
			p = smprint("/%s/lib/lib%s.a", objtype, name);
		}
		fd = open(p, OREAD);
		if(fd >= 0){
			close(fd);
			input(p);
			return;
		}
		free(p);
	}
	fatal("can't find -l%s", name);
}

/* --wrap=name: references to name mean __wrap_name, and __real_name means name (lld's addWrappedSymbols, redirectSymbols) */
typedef struct Wrapped Wrapped;
struct Wrapped {
	Sym	*sym;
	Sym	*real;
	Sym	*wrap;
};

static Sym*
unusedundef(char *name, int bind)
{
	Sym *s;

	s = insert(name);
	resolveundef(s, nil, bind, STT_NOTYPE, 0);
	return s;
}

static void
wrapsyms(void)
{
	Wrapped w[Maxwrap];
	int i, j, nw, *p1, *p2, *p3;
	Sym *sym, *real, tmp;
	Obj *o;

	nw = 0;
	for(i = 0; i < nwrap; i++){
		for(j = 0; j < i; j++)
			if(strcmp(wrap[j], wrap[i]) == 0)
				break;
		if(j < i)
			continue;
		sym = lookup(wrap[i]);
		if(sym == nil)
			continue;
		w[nw].wrap = unusedundef(smprint("__wrap_%s", wrap[i]), sym->bind);
		real = lookup(smprint("__real_%s", wrap[i]));
		if(real != nil){
			unusedundef(wrap[i], sym->bind);
			sym->bind = real->bind;
		}
		w[nw].real = unusedundef(smprint("__real_%s", wrap[i]), STB_GLOBAL);
		w[nw].sym = sym;
		nw++;
	}
	if(nw == 0)
		return;
	for(o = objs; o != nil; o = o->next)
		for(i = o->firstglobal; i < o->nsym; i++)
			for(j = 0; j < nw; j++){
				if(o->sym[i] == w[j].sym){
					o->sym[i] = w[j].wrap;
					break;
				}
				if(o->sym[i] == w[j].real){
					o->sym[i] = w[j].sym;
					break;
				}
			}
	for(j = 0; j < nw; j++){
		p1 = slot(w[j].sym->name);
		p2 = slot(w[j].real->name);
		p3 = slot(w[j].wrap->name);
		*p2 = *p1;
		*p1 = *p3;
		if(w[j].sym->usedobj)
			w[j].wrap->usedobj = 1;
		if(w[j].real->usedobj)
			w[j].sym->usedobj = 1;
		else if(w[j].sym->kind != Kdef)
			w[j].sym->usedobj = 0;
		/* the real one's slot keeps a copy of what it now means, never written out */
		tmp = *w[j].sym;
		*w[j].real = tmp;
		w[j].real->usedobj = 0;
	}
}

static void
usage(void)
{
	fprint(2, "usage: ld [-ks] [-o out] [-e entry] [-L dir] [--wrap=name] file... [-l name]\n");
	exits("usage");
}

void
main(int argc, char *argv[])
{
	char *out, *a;
	int i, fd;
	uchar *bin;
	vlong n;
	Sym *s;

	out = "a.out";
	/* first the directories, which a -l anywhere searches, as other linkers do, and -s */
	for(i = 1; i < argc; i++){
		a = argv[i];
		if(strcmp(a, "-o") == 0 || strcmp(a, "-e") == 0 || strcmp(a, "-l") == 0)
			i++;
		else if(strcmp(a, "-s") == 0)
			strip = 1;
		else if(strcmp(a, "-k") == 0)
			kernel = 1;
		else if(strncmp(a, "-L", 2) == 0){
			if(nlibdir == Maxlib)
				fatal("too many -L");
			if(a[2] != 0)
				libdir[nlibdir++] = a+2;
			else if(i+1 < argc)
				libdir[nlibdir++] = argv[++i];
		}
	}
	for(i = 1; i < argc; i++){
		a = argv[i];
		if(strcmp(a, "-o") == 0 || strcmp(a, "-e") == 0 || strcmp(a, "-l") == 0 || strcmp(a, "-L") == 0){
			if(i+1 == argc)
				usage();
			if(a[1] == 'o')
				out = argv[++i];
			else if(a[1] == 'e')
				entry = argv[++i];
			else if(a[1] == 'l')
				library(argv[++i]);
			else
				i++;
		}else if(strncmp(a, "-L", 2) == 0)
			;
		else if(strncmp(a, "-l", 2) == 0)
			library(a+2);
		else if(strncmp(a, "--wrap=", 7) == 0){
			if(nwrap == Maxwrap)
				fatal("too many --wrap");
			wrap[nwrap++] = a+7;
		}else if(strcmp(a, "-static") == 0 || strcmp(a, "-s") == 0 || strcmp(a, "-k") == 0)
			;	/* every program is (D6); -s and -k were seen */
		else if(a[0] == '-' && a[1] != 0)
			usage();
		else
			input(a);
	}
	if(nfiles == 0)
		usage();
	for(i = 0; i < nfiles; i++){
		if(files[i]->lazy)
			parselazy(files[i]);
		else
			parse(files[i]);
	}
	s = lookup(entry);
	if(s != nil){
		s->usedobj = 1;
		if(s->kind == Klazy)
			extract(s);
	}
	wrapsyms();
	if(nerr)
		exits("errors");
	lay();
	if(nerr)
		exits("errors");
	bin = output(&n);
	if(nerr)
		exits("errors");
	fd = create(out, OWRITE, 0777);
	if(fd < 0)
		fatal("can't create %s: %r", out);
	if(write(fd, bin, n) != n)
		fatal("can't write %s: %r", out);
	close(fd);
	exits(nil);
}
