/*
 * as.c: the assembler's reading of its source (as.h). A line is cut
 * into statements at ; outside strings, with comments taken out (/ * * /
 * anywhere, # on x86-64 and // on AArch64); a statement is labels, then a directive or
 * an instruction. Expressions are an added symbol, a subtracted one and
 * a number, as GNU's are once folded; anything with a symbol in it is
 * settled after layout (elf.c). The order symbols are first seen in,
 * the start of each section among them, is the symbol table's order, as
 * it is in LLVM's.
 */

#include "as.h"

enum {
	Nhash	= 4096,
	Maxerr	= 20,
	Nnum	= 100,		/* numeric labels 0: to 99: */
	Nline	= 4096,
};

#ifdef __aarch64__
Arch	*arch = &arm64;
#else
Arch	*arch = &amd64;
#endif
Sect	*sects;
Sect	*cursect;
Sym	*syms;
int	lineno;
char	*filename = "-";

static Sym	*hash[Nhash];
static Sym	**lastsym = &syms;
static Sect	**lastsect = &sects;
static int	nerr;
static int	nnum[Nnum];
static int	incomment;

/* each 1f: whether the label it names ever comes is known only at the end (LLVM says so there too) */
static struct {
	Sym	*sym;
	char	*file;
	int	line;
}	*fwd;
static int	nfwd;
static int	capfwd;

static void	directive(char*, char*);

void
fatal(char *fmt, ...)
{
	va_list arg;
	char buf[256];

	va_start(arg, fmt);
	vsnprint(buf, sizeof buf, fmt, arg);
	va_end(arg);
	fprint(2, "as: %s\n", buf);
	exits("error");
}

void
error(char *fmt, ...)
{
	va_list arg;
	char buf[256];

	va_start(arg, fmt);
	vsnprint(buf, sizeof buf, fmt, arg);
	va_end(arg);
	if(lineno > 0)
		fprint(2, "as: %s:%d: %s\n", filename, lineno, buf);
	else
		fprint(2, "as: %s: %s\n", filename, buf);
	if(++nerr >= Maxerr)
		fatal("too many errors");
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

static int
isdigitc(int c)
{
	return c >= '0' && c <= '9';
}

static int
issymc(int c, int first)
{
	if((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.' || c == '$')
		return 1;
	return !first && isdigitc(c);
}

char*
skipsp(char *s)
{
	while(*s == ' ' || *s == '\t' || *s == '\r')
		s++;
	return s;
}

/* a symbol, first seen now if it hasn't been */
static Sym*
newsym(char *name)
{
	Sym *s;

	s = emalloc(sizeof *s);
	s->name = name;
	s->temp = strncmp(name, ".L", 2) == 0 || name[0] == '\001';
	*lastsym = s;
	lastsym = &s->link;
	return s;
}

Sym*
lookup(char *name)
{
	Sym *s;
	uint h;
	char *p;

	h = 0;
	for(p = name; *p; p++)
		h = h*31 + (uchar)*p;
	h %= Nhash;
	for(s = hash[h]; s != nil; s = s->hash)
		if(strcmp(s->name, name) == 0)
			return s;
	s = newsym(estrdup(name));
	s->hash = hash[h];
	hash[h] = s;
	return s;
}

static int
nobits(Sect *s)
{
	return s->type == SHT_NOBITS;
}

Frag*
newfrag(int kind)
{
	Frag *f;

	f = emalloc(sizeof *f);
	f->kind = kind;
	f->line = lineno;
	if(cursect->last != nil)
		cursect->last->next = f;
	else
		cursect->first = f;
	cursect->last = f;
	return f;
}

/* the fragment bytes go on the end of: zeros alone in a section of no bits */
Frag*
datafrag(void)
{
	int kind;

	kind = nobits(cursect) ? Fzero : Fdata;
	if(cursect->last != nil && cursect->last->kind == kind)
		return cursect->last;
	return newfrag(kind);
}

void
emit(uchar *p, int n)
{
	Frag *f;
	int i;

	f = datafrag();
	if(f->kind == Fzero){
		for(i = 0; i < n; i++)
			if(p[i] != 0){
				error("non-zero bytes in %s, which has no bits", cursect->name);
				break;
			}
		f->len += n;
		return;
	}
	if(f->len+n > f->cap){
		f->cap = f->cap*2 + n + 64;
		f->buf = erealloc(f->buf, f->cap);
	}
	memmove(f->buf+f->len, p, n);
	f->len += n;
}

void
emit1(int c)
{
	uchar b;

	b = c;
	emit(&b, 1);
}

void
emitle(u64 v, int n)
{
	uchar b[8];
	int i;

	for(i = 0; i < n; i++)
		b[i] = v >> 8*i;
	emit(b, n);
}

static void
zeros(vlong n)
{
	Frag *f;

	if(nobits(cursect)){
		datafrag()->len += n;
		return;
	}
	f = newfrag(Fzero);
	f->len = n;
}

Fix*
addfix(Frag *f, vlong off, int kind, int size, int pcrel, Expr *e)
{
	Fix *x;

	if(f->kind != Fdata && f->kind != Fjump){
		error("a value owed in %s, which has no bits", cursect->name);
		return nil;
	}
	if(f->nfix == f->capfix){
		f->capfix = f->capfix*2 + 4;
		f->fix = erealloc(f->fix, f->capfix * sizeof f->fix[0]);
	}
	x = &f->fix[f->nfix++];
	memset(x, 0, sizeof *x);
	x->off = off;
	x->kind = kind;
	x->size = size;
	x->pcrel = pcrel;
	x->e = *e;
	x->line = lineno;
	return x;
}

vlong
symaddr(Sym *s)
{
	return s->frag->addr + s->off;
}

/* a symbol defined here */
static void
define(Sym *s)
{
	Frag *f;

	if(s->sect != nil || s->common){
		error("%s is already defined", s->name);
		return;
	}
	f = cursect->last;
	if(f == nil || (f->kind != Fdata && f->kind != Fzero))
		f = datafrag();
	s->sect = cursect;
	s->frag = f;
	s->off = f->len;
	if(cursect->flags & SHF_TLS)
		s->type = STT_TLS;
}

/* where the source is now, as a symbol of its own */
Sym*
symdot(void)
{
	Sym *s;

	s = emalloc(sizeof *s);
	s->name = ".";
	s->temp = 1;
	define(s);
	return s;
}

/*
 * AArch64's mapping symbols: a local $x where instructions start in a
 * section, $d where data does (AAELF64, "Mapping symbols"), each a
 * symbol of its own, as LLVM's streamer makes them; alignment changes
 * neither.
 */
void
mapsym(int what)
{
	Sym *s;

	if(!arch->mapsyms || cursect->map == what)
		return;
	cursect->map = what;
	s = newsym(what == Mcode ? "$x" : "$d");
	s->temp = 0;
	define(s);
}

static Sect*
newsect(char *name, u32 type, u64 flags)
{
	Sect *s, *old;
	Sym *y;

	s = emalloc(sizeof *s);
	s->name = estrdup(name);
	s->type = type;
	s->flags = flags;
	s->align = 1;
	if((flags & SHF_EXECINSTR) && arch->codealign)
		s->align = arch->codealign;
	*lastsect = s;
	lastsect = &s->next;
	y = newsym(s->name);
	y->temp = 0;
	y->type = STT_SECTION;
	y->secsym = s;
	s->sym = y;
	old = cursect;
	cursect = s;
	y->sect = s;
	y->frag = datafrag();
	cursect = old;
	return s;
}

static Sect*
findsect(char *name)
{
	Sect *s;

	for(s = sects; s != nil; s = s->next)
		if(strcmp(s->name, name) == 0)
			return s;
	return nil;
}

/* the name at s, into buf: its letters, or what's between quotes */
static char*
symname(char *s, char *buf, int n)
{
	int i;

	i = 0;
	if(*s == '"'){
		for(s++; *s != '"'; s++){
			if(*s == 0){
				error("a name's quote isn't closed");
				break;
			}
			if(i < n-1)
				buf[i++] = *s;
		}
		if(*s == '"')
			s++;
	}else
		while(issymc(*s, i == 0) && i < n-1)
			buf[i++] = *s++;
	buf[i] = 0;
	return s;
}

static char*
numname(int n, int which)
{
	static char buf[32];

	snprint(buf, sizeof buf, "\001%d.%d", n, which);
	return buf;
}

static void
combine(Expr *a, Expr *b, int neg)
{
	Sym *add, *sub;

	add = neg ? b->sub : b->add;
	sub = neg ? b->add : b->sub;
	a->off = neg ? (uvlong)a->off - b->off : (uvlong)a->off + b->off;
	if(add != nil){
		if(a->sub == add)
			a->sub = nil;
		else if(a->add == nil)
			a->add = add;
		else
			error("more than one symbol added");
	}
	if(sub != nil){
		if(a->add == sub)
			a->add = nil;
		else if(a->sub == nil)
			a->sub = sub;
		else
			error("more than one symbol subtracted");
	}
	if(b->spec)
		a->spec = b->spec;
}

int
isconst(Expr *e, vlong *v)
{
	if(e->add != nil || e->sub != nil)
		return 0;
	*v = e->off;
	return 1;
}

static int
digitval(int c)
{
	if(c >= '0' && c <= '9')
		return c - '0';
	if(c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if(c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return 99;
}

static char*
number(char *s, Expr *e)
{
	uvlong v;
	int base, d;
	char *p;

	/* 1f, 1b: the numeric label next, or last */
	for(p = s; isdigitc(*p); p++)
		;
	if((*p == 'f' || *p == 'b') && !issymc(p[1], 0) && !(s[0] == '0' && p == s+1 && *p == 'b' && (p[1] == '0' || p[1] == '1'))){
		d = 0;
		for(; s < p; s++)
			d = d*10 + *s - '0';
		if(d >= Nnum){
			error("numeric label %d: at most %d", d, Nnum-1);
			return p+1;
		}
		if(*p == 'b' && nnum[d] == 0)
			error("%db: no %d: before it", d, d);
		e->add = lookup(numname(d, *p == 'f' ? nnum[d]+1 : nnum[d]));
		if(*p == 'f'){
			if(nfwd == capfwd){
				capfwd = capfwd*2 + 16;
				fwd = erealloc(fwd, capfwd * sizeof fwd[0]);
			}
			fwd[nfwd].sym = e->add;
			fwd[nfwd].file = filename;
			fwd[nfwd].line = lineno;
			nfwd++;
		}
		return p+1;
	}
	base = 10;
	if(s[0] == '0' && (s[1] == 'x' || s[1] == 'X')){
		base = 16;
		s += 2;
	}else if(s[0] == '0' && (s[1] == 'b' || s[1] == 'B')){
		base = 2;
		s += 2;
	}else if(s[0] == '0')
		base = 8;
	v = 0;
	for(; (d = digitval(*s)) < base; s++)
		v = v*base + d;
	if(issymc(*s, 0))
		error("a number with %c in it", *s);
	e->off = v;
	return s;
}

static struct {
	char	*name;
	int	spec;
} specs[] = {
	{"plt",	Splt},
	{"PLT",	Splt},
	{"gotpcrel", Sgotpcrel},
	{"GOTPCREL", Sgotpcrel},
	{"tpoff", Stpoff},
	{"TPOFF", Stpoff},
	{"gottpoff", Sgottpoff},
	{"GOTTPOFF", Sgottpoff},
};

static char*
binop(char*, Expr*, int);

static char*
primary(char *s, Expr *e)
{
	char buf[256];
	vlong v;
	uint i;
	Expr t;

	memset(e, 0, sizeof *e);
	s = skipsp(s);
	switch(*s){
	case '-':
	case '+':
	case '~':
		i = *s;
		s = primary(s+1, e);
		if(i == '-'){
			t = *e;
			memset(e, 0, sizeof *e);
			combine(e, &t, 1);
		}else if(i == '~'){
			if(!isconst(e, &v))
				error("~ of a symbol");
			e->off = ~e->off;
		}
		return s;
	case '(':
		s = binop(s+1, e, 1);
		s = skipsp(s);
		if(*s != ')')
			error("a ( with no )");
		else
			s++;
		return s;
	case '\'':
		e->off = (uchar)s[1];
		if(s[1] == 0)
			return s+1;
		s += 2;
		if(*s == '\'')
			s++;
		return s;
	}
	if(isdigitc(*s))
		return number(s, e);
	if(*s == '.' && !issymc(s[1], 0)){
		e->add = symdot();
		return s+1;
	}
	if(*s == '"' || issymc(*s, 1)){
		s = symname(s, buf, sizeof buf);
		e->add = lookup(buf);
		if(*s == '@'){
			s = symname(s+1, buf, sizeof buf);
			for(i = 0; i < nelem(specs); i++)
				if(strcmp(specs[i].name, buf) == 0)
					break;
			if(i == nelem(specs))
				error("@%s: not a kind of reference this knows", buf);
			else
				e->spec = specs[i].spec;
		}
		return s;
	}
	error("an expression expected at '%s'", s);
	return s;
}

/* GNU's precedence: * / % << >> bind tighter than | & ^, which bind tighter than + - */
static char*
binop(char *s, Expr *e, int prec)
{
	Expr r;
	vlong a, b;
	int op;

	if(prec > 3)
		return primary(s, e);
	s = binop(s, e, prec+1);
	for(;;){
		s = skipsp(s);
		op = 0;
		switch(prec){
		case 1:
			if(*s == '+' || *s == '-')
				op = *s;
			break;
		case 2:
			if(*s == '|' || *s == '&' || *s == '^')
				op = *s;
			break;
		case 3:
			if(*s == '*' || *s == '/')
				op = *s;
			else if(s[0] == '<' && s[1] == '<')
				op = 'L';
			else if(s[0] == '>' && s[1] == '>')
				op = 'R';
			break;
		}
		if(op == 0)
			return s;
		s = binop(s + (op == 'L' || op == 'R' ? 2 : 1), &r, prec+1);
		if(op == '+' || op == '-'){
			combine(e, &r, op == '-');
			continue;
		}
		if(!isconst(e, &a) || !isconst(&r, &b)){
			error("an operation on a symbol that only + and - may have");
			continue;
		}
		switch(op){
		case '|':	a |= b; break;
		case '&':	a &= b; break;
		case '^':	a ^= b; break;
		case '*':	a = (uvlong)a * b; break;
		case '/':
			if(b == 0){
				error("division by zero");
				break;
			}
			a /= b;
			break;
		case 'L':	a = (uvlong)a << (b & 63); break;
		case 'R':	a >>= b & 63; break;
		}
		e->off = a;
	}
}

static struct {
	char	*name;
	int	spec;
} aspecs[] = {
	{"lo12", Slo12},
	{"got", Sgot},
	{"got_lo12", Sgotlo12},
	{"gottprel", Sgottprel},
	{"gottprel_lo12", Sgottprello12},
	{"tprel_hi12", Stprelhi12},
	{"tprel_lo12", Stprello12},
	{"tprel_lo12_nc", Stprello12nc},
	{"abs_g0", Sabsg0},
	{"abs_g0_nc", Sabsg0nc},
	{"abs_g1", Sabsg1},
	{"abs_g1_nc", Sabsg1nc},
	{"abs_g2", Sabsg2},
	{"abs_g2_nc", Sabsg2nc},
	{"abs_g3", Sabsg3},
};

/* an expression; on AArch64, :lo12:... before it says which part of it is wanted */
char*
expr(char *s, Expr *e)
{
	char buf[32];
	uint i;
	int n;

	s = skipsp(s);
	if(*s != ':' || arch->hashcomment)
		return binop(s, e, 1);
	for(n = 0, s++; *s && *s != ':' && n < (int)sizeof buf-1; )
		buf[n++] = *s++;
	buf[n] = 0;
	if(*s != ':'){
		error("a :%s with no : after it", buf);
		memset(e, 0, sizeof *e);
		return s;
	}
	for(i = 0; i < nelem(aspecs); i++)
		if(strcmp(aspecs[i].name, buf) == 0)
			break;
	s = binop(s+1, e, 1);
	if(i == nelem(aspecs))
		error(":%s: not a kind of reference this knows", buf);
	else
		e->spec = aspecs[i].spec;
	return s;
}

/* the expression at s, which must be a number now */
static char*
constant(char *s, vlong *v)
{
	Expr e;

	s = expr(s, &e);
	if(!isconst(&e, v)){
		error("a number expected, not a symbol");
		*v = 0;
	}
	return s;
}

static char*
comma(char *s)
{
	s = skipsp(s);
	if(*s == ',')
		return skipsp(s+1);
	if(*s != 0)
		error("a , expected at '%s'", s);
	return s;
}

static void
endstmt(char *s)
{
	s = skipsp(s);
	if(*s != 0)
		error("'%s' after the statement", s);
}

static void
switchsect(char *name, u32 type, u64 flags)
{
	Sect *s;

	s = findsect(name);
	if(s == nil)
		s = newsect(name, type, flags);
	cursect = s;
}

static int
hasprefix(char *name, char *p)
{
	int n;

	n = strlen(p);
	return strncmp(name, p, n) == 0 && (name[n] == 0 || name[n] == '.');
}

/* .section name[,"flags"[,@type[,entsize]]]: LLVM's defaults for a name, and the flags given added to them */
static void
dsection(char *s)
{
	char name[256], word[64];
	u32 type;
	u64 flags;
	vlong ent;
	Sect *sp;

	s = skipsp(s);
	if(*s == '"')
		s = symname(s, name, sizeof name);
	else{
		int i;

		for(i = 0; *s && *s != ',' && *s != ' ' && *s != '\t' && i < (int)sizeof name-1; )
			name[i++] = *s++;
		name[i] = 0;
	}
	flags = 0;
	type = SHT_PROGBITS;
	if(hasprefix(name, ".rodata") || strcmp(name, ".rodata1") == 0)
		flags = SHF_ALLOC;
	else if(strcmp(name, ".init") == 0 || strcmp(name, ".fini") == 0 || hasprefix(name, ".text"))
		flags = SHF_ALLOC|SHF_EXECINSTR;
	else if(hasprefix(name, ".data") || strcmp(name, ".data1") == 0 || hasprefix(name, ".bss")
	|| hasprefix(name, ".init_array") || hasprefix(name, ".fini_array") || hasprefix(name, ".preinit_array"))
		flags = SHF_ALLOC|SHF_WRITE;
	else if(hasprefix(name, ".tdata") || hasprefix(name, ".tbss"))
		flags = SHF_ALLOC|SHF_WRITE|SHF_TLS;
	if(strncmp(name, ".note", 5) == 0)
		type = SHT_NOTE;
	else if(hasprefix(name, ".init_array"))
		type = SHT_INIT_ARRAY;
	else if(hasprefix(name, ".fini_array"))
		type = SHT_FINI_ARRAY;
	else if(hasprefix(name, ".preinit_array"))
		type = SHT_PREINIT_ARRAY;
	else if(hasprefix(name, ".bss") || hasprefix(name, ".tbss"))
		type = SHT_NOBITS;
	ent = 0;
	s = skipsp(s);
	if(*s == ','){
		s = skipsp(s+1);
		if(*s != '"')
			error(".section's flags are a string");
		else{
			for(s++; *s && *s != '"'; s++)
				switch(*s){
				case 'a':	flags |= SHF_ALLOC; break;
				case 'w':	flags |= SHF_WRITE; break;
				case 'x':	flags |= SHF_EXECINSTR; break;
				case 'M':	flags |= SHF_MERGE; break;
				case 'S':	flags |= SHF_STRINGS; break;
				case 'T':	flags |= SHF_TLS; break;
				default:	error(".section's flag %c: not one this knows", *s);
				}
			if(*s == '"')
				s++;
		}
		s = skipsp(s);
		if(*s == ','){
			s = skipsp(s+1);
			if(*s != '@' && *s != '%')
				error(".section's type starts with @");
			s = symname(s+1, word, sizeof word);
			if(strcmp(word, "progbits") == 0)
				type = SHT_PROGBITS;
			else if(strcmp(word, "nobits") == 0)
				type = SHT_NOBITS;
			else if(strcmp(word, "note") == 0)
				type = SHT_NOTE;
			else if(strcmp(word, "init_array") == 0)
				type = SHT_INIT_ARRAY;
			else if(strcmp(word, "fini_array") == 0)
				type = SHT_FINI_ARRAY;
			else if(strcmp(word, "preinit_array") == 0)
				type = SHT_PREINIT_ARRAY;
			else
				error(".section's type %s: not one this knows", word);
			s = skipsp(s);
			if(*s == ','){
				s = constant(s+1, &ent);
			}
		}
	}
	endstmt(s);
	sp = findsect(name);
	if(sp == nil){
		sp = newsect(name, type, flags);
		sp->entsize = ent;
	}
	cursect = sp;
}

static void
dalign(char *s, int pow2)
{
	vlong a, fill, max;
	int hasfill;
	Frag *f;

	s = constant(s, &a);
	fill = 0;
	max = 0;
	hasfill = 0;
	s = skipsp(s);
	if(*s == ','){
		s = skipsp(s+1);
		if(*s != ',' && *s != 0){
			s = constant(s, &fill);
			hasfill = 1;
		}
		s = skipsp(s);
		if(*s == ',')
			s = constant(s+1, &max);
	}
	endstmt(s);
	if(pow2){
		if(a < 0 || a > 32){
			error("alignment 2^%lld is too large", a);
			return;
		}
		a = 1LL << a;
	}
	if(a <= 0 || (a & (a-1)) != 0){
		error("alignment %lld isn't a power of two", a);
		return;
	}
	if(a > cursect->align)
		cursect->align = a;
	f = newfrag(Falign);
	f->align = a;
	f->max = max;
	if(hasfill || !(cursect->flags & SHF_EXECINSTR) || nobits(cursect))
		f->fill = fill & 0xff;
	else
		f->fill = -1;
	if(nobits(cursect) && f->fill != 0)
		error("non-zero fill in %s, which has no bits", cursect->name);
}

static void
ddata(char *s, int size)
{
	Expr e;
	vlong v;
	Frag *f;

	mapsym(Mdata);
	for(;;){
		s = expr(s, &e);
		if(isconst(&e, &v) && e.spec == Snone){
			if(size < 8 && (v < -(1LL << (8*size-1)) || v > (vlong)((1ULL << 8*size) - 1)))
				error("%lld doesn't fit in %d bytes", v, size);
			emitle(v, size);
		}else{
			f = datafrag();
			addfix(f, f->len, Kdata, size, 0, &e);
			emitle(0, size);
		}
		s = skipsp(s);
		if(*s != ',')
			break;
		s++;
	}
	endstmt(s);
}

static int
escape(char **sp)
{
	char *s;
	int c, n;

	s = *sp;
	c = *s++;
	switch(c){
	case 'n':	c = '\n'; break;
	case 't':	c = '\t'; break;
	case 'r':	c = '\r'; break;
	case 'b':	c = '\b'; break;
	case 'f':	c = '\f'; break;
	case 'v':	c = '\v'; break;
	case 'a':	c = '\a'; break;
	case '\\':
	case '"':
	case '\'':
		break;
	case 'x':
	case 'X':
		if(digitval(*s) >= 16){
			error("\\x with no digits");
			break;
		}
		for(c = 0; digitval(*s) < 16; s++)
			c = c*16 + digitval(*s);
		break;
	default:
		if(c >= '0' && c <= '7'){
			c -= '0';
			for(n = 1; n < 3 && *s >= '0' && *s <= '7'; n++)
				c = c*8 + *s++ - '0';
			break;
		}
		error("\\%c: not an escape this knows", c);
	}
	*sp = s;
	return c & 0xff;
}

static void
dascii(char *s, int nul)
{
	mapsym(Mdata);
	for(;;){
		s = skipsp(s);
		if(*s != '"'){
			error("a string expected");
			return;
		}
		for(s++; *s != '"'; ){
			if(*s == 0){
				error("a string's quote isn't closed");
				return;
			}
			if(*s == '\\'){
				s++;
				emit1(escape(&s));
			}else
				emit1(*s++);
		}
		s++;
		if(nul)
			emit1(0);
		s = skipsp(s);
		if(*s != ',')
			break;
		s++;
	}
	endstmt(s);
}

static void
dfill(char *s)
{
	vlong n, size, val, i;

	size = 1;
	val = 0;
	s = constant(s, &n);
	s = skipsp(s);
	if(*s == ','){
		s = constant(s+1, &size);
		s = skipsp(s);
		if(*s == ',')
			s = constant(s+1, &val);
	}
	endstmt(s);
	if(n < 0 || size < 0){
		error(".fill of less than nothing");
		return;
	}
	/* no mapping symbol: LLVM's AArch64 streamer makes none for .fill */
	if(size > 8)
		size = 8;
	if(val == 0 || size == 0){
		zeros(n*size);
		return;
	}
	for(i = 0; i < n; i++)
		emitle(val, size);
}

static void
dspace(char *s)
{
	vlong n, val, i;

	val = 0;
	s = constant(s, &n);
	s = skipsp(s);
	if(*s == ',')
		s = constant(s+1, &val);
	endstmt(s);
	if(n < 0){
		error("space of less than nothing");
		return;
	}
	mapsym(Mdata);
	if((val & 0xff) == 0){
		zeros(n);
		return;
	}
	for(i = 0; i < n; i++)
		emit1(val);
}

/* a list of names, each given to f */
static void
names(char *s, void (*f)(Sym*, int), int arg)
{
	char buf[256];

	for(;;){
		s = skipsp(s);
		if(*s != '"' && !issymc(*s, 1)){
			error("a name expected");
			return;
		}
		s = symname(s, buf, sizeof buf);
		f(lookup(buf), arg);
		s = skipsp(s);
		if(*s != ',')
			break;
		s++;
	}
	endstmt(s);
}

static void
setbind(Sym *s, int bind)
{
	s->bind = bind;
	if(bind != STB_LOCAL)
		s->global = 1;
	else
		s->global = 0;
}

static void
setvis(Sym *s, int vis)
{
	s->vis = vis;
}

static void
dtype(char *s)
{
	char buf[256], word[64];
	Sym *y;

	s = symname(skipsp(s), buf, sizeof buf);
	y = lookup(buf);
	s = skipsp(s);
	if(*s == ',')
		s = skipsp(s+1);
	if(*s == '@' || *s == '%' || *s == '#')
		s++;
	if(*s == '"')
		s = symname(s, word, sizeof word);
	else
		s = symname(s, word, sizeof word);
	if(strcmp(word, "function") == 0 || strcmp(word, "STT_FUNC") == 0)
		y->type = STT_FUNC;
	else if(strcmp(word, "object") == 0 || strcmp(word, "STT_OBJECT") == 0)
		y->type = STT_OBJECT;
	else if(strcmp(word, "notype") == 0 || strcmp(word, "STT_NOTYPE") == 0)
		y->type = STT_NOTYPE;
	else if(strcmp(word, "tls_object") == 0 || strcmp(word, "STT_TLS") == 0)
		y->type = STT_TLS;
	else
		error(".type %s: not a type this knows", word);
	endstmt(s);
}

static void
dsize(char *s)
{
	char buf[256];
	Sym *y;

	s = symname(skipsp(s), buf, sizeof buf);
	y = lookup(buf);
	s = comma(s);
	s = expr(s, &y->size);
	y->hassize = 1;
	endstmt(s);
}

static void
dcomm(char *s)
{
	char buf[256];
	vlong size, align;
	Sym *y;

	s = symname(skipsp(s), buf, sizeof buf);
	y = lookup(buf);
	s = comma(s);
	s = constant(s, &size);
	align = 1;
	s = skipsp(s);
	if(*s == ','){
		s = constant(s+1, &align);
		if(arch->alignpow2 && 0)
			align = 1LL << align;
	}
	endstmt(s);
	if(y->sect != nil){
		error("%s is already defined", y->name);
		return;
	}
	if(align <= 0 || (align & (align-1)) != 0){
		error(".comm's alignment %lld isn't a power of two", align);
		return;
	}
	y->common = 1;
	y->csize = size;
	y->calign = align;
	y->global = 1;
	y->bind = STB_GLOBAL;
	y->type = STT_OBJECT;
}

static void
directive(char *d, char *s)
{
	if(strcmp(d, "text") == 0){
		endstmt(s);
		switchsect(".text", SHT_PROGBITS, SHF_ALLOC|SHF_EXECINSTR);
	}else if(strcmp(d, "data") == 0){
		endstmt(s);
		switchsect(".data", SHT_PROGBITS, SHF_ALLOC|SHF_WRITE);
	}else if(strcmp(d, "bss") == 0){
		endstmt(s);
		switchsect(".bss", SHT_NOBITS, SHF_ALLOC|SHF_WRITE);
	}else if(strcmp(d, "section") == 0)
		dsection(s);
	else if(strcmp(d, "balign") == 0)
		dalign(s, 0);
	else if(strcmp(d, "p2align") == 0)
		dalign(s, 1);
	else if(strcmp(d, "align") == 0)
		dalign(s, arch->alignpow2);
	else if(strcmp(d, "byte") == 0)
		ddata(s, 1);
	else if(strcmp(d, "short") == 0 || strcmp(d, "hword") == 0 || strcmp(d, "2byte") == 0 || strcmp(d, "value") == 0)
		ddata(s, 2);
	else if(strcmp(d, "int") == 0 || strcmp(d, "long") == 0 || strcmp(d, "4byte") == 0)
		ddata(s, 4);
	else if(strcmp(d, "word") == 0)
		ddata(s, arch->wordsize);
	else if(strcmp(d, "quad") == 0 || strcmp(d, "8byte") == 0 || strcmp(d, "xword") == 0 || strcmp(d, "dword") == 0)
		ddata(s, 8);
	else if(strcmp(d, "ascii") == 0)
		dascii(s, 0);
	else if(strcmp(d, "asciz") == 0 || strcmp(d, "string") == 0)
		dascii(s, 1);
	else if(strcmp(d, "fill") == 0)
		dfill(s);
	else if(strcmp(d, "zero") == 0 || strcmp(d, "skip") == 0 || strcmp(d, "space") == 0)
		dspace(s);
	else if(strcmp(d, "globl") == 0 || strcmp(d, "global") == 0)
		names(s, setbind, STB_GLOBAL);
	else if(strcmp(d, "weak") == 0)
		names(s, setbind, STB_WEAK);
	else if(strcmp(d, "local") == 0)
		names(s, setbind, STB_LOCAL);
	else if(strcmp(d, "hidden") == 0)
		names(s, setvis, STV_HIDDEN);
	else if(strcmp(d, "type") == 0)
		dtype(s);
	else if(strcmp(d, "size") == 0)
		dsize(s);
	else if(strcmp(d, "comm") == 0)
		dcomm(s);
	else
		error(".%s: not a directive this knows", d);
}

static void
label(char *name)
{
	vlong n;
	char *p;

	if(isdigitc(name[0])){
		n = 0;
		for(p = name; isdigitc(*p); p++)
			n = n*10 + *p - '0';
		if(n >= Nnum){
			error("numeric label %lld: at most %d", n, Nnum-1);
			return;
		}
		nnum[n]++;
		define(lookup(numname(n, nnum[n])));
		return;
	}
	define(lookup(name));
}

static void
statement(char *s)
{
	char buf[256], *t;
	int i;

	for(;;){
		s = skipsp(s);
		if(*s == 0)
			return;
		t = s;
		if(isdigitc(*s)){
			for(i = 0; isdigitc(*t) && i < (int)sizeof buf-1; )
				buf[i++] = *t++;
			buf[i] = 0;
		}else if(*s == '"' || issymc(*s, 1))
			t = symname(s, buf, sizeof buf);
		else
			break;
		t = skipsp(t);
		if(*t != ':' || buf[0] == 0)
			break;
		label(buf);
		s = t+1;
	}
	for(i = 0; s[i] && s[i] != ' ' && s[i] != '\t' && i < (int)sizeof buf-1; i++)
		buf[i] = s[i];
	buf[i] = 0;
	t = skipsp(s+i);
	if(buf[0] == '.')
		directive(buf+1, t);
	else
		arch->ins(buf, t);
}

/* one line: its comments out, cut at ; into statements */
static void
line(char *s)
{
	static char *buf;
	static int nbuf;
	int n, quote, i;

	n = strlen(s);
	if(n+1 > nbuf){
		nbuf = n+1;
		buf = erealloc(buf, nbuf);
	}
	i = 0;
	quote = 0;
	for(; *s; s++){
		if(incomment){
			if(s[0] == '*' && s[1] == '/'){
				incomment = 0;
				s++;
				buf[i++] = ' ';
			}
			continue;
		}
		if(quote){
			buf[i++] = *s;
			if(*s == '\\' && s[1] != 0)
				buf[i++] = *++s;
			else if(*s == '"')
				quote = 0;
			continue;
		}
		if(s[0] == '/' && s[1] == '*'){
			incomment = 1;
			s++;
			continue;
		}
		if((*s == '#' && arch->hashcomment) || (!arch->hashcomment && s[0] == '/' && s[1] == '/'))
			break;
		if(*s == ';'){
			buf[i] = 0;
			statement(buf);
			i = 0;
			continue;
		}
		if(*s == '"')
			quote = 1;
		buf[i++] = *s;
	}
	buf[i] = 0;
	statement(buf);
}

static char*
readall(char *name)
{
	char *buf;
	vlong n, cap;
	long r;
	int fd;

	if(strcmp(name, "-") == 0)
		fd = 0;
	else if((fd = open(name, OREAD)) < 0)
		fatal("can't open %s: %r", name);
	cap = 8192;
	buf = emalloc(cap);
	n = 0;
	for(;;){
		if(n+4096+1 > cap){
			cap *= 2;
			buf = erealloc(buf, cap);
		}
		r = read(fd, buf+n, 4096);
		if(r < 0)
			fatal("can't read %s: %r", name);
		if(r == 0)
			break;
		n += r;
	}
	if(fd != 0)
		close(fd);
	buf[n] = 0;
	if(memchr(buf, 0, n) != nil)
		fatal("%s has a zero byte in it", name);
	return buf;
}

static void
assemble(char *name)
{
	char *buf, *s, *e;
	usize n;

	filename = name;
	buf = readall(name);
	lineno = 0;
	for(s = buf; *s; s = e){
		e = strchr(s, '\n');
		if(e != nil)
			*e++ = 0;
		else
			e = s + strlen(s);
		/* a line from Windows ends \r\n: LLVM's lexer takes the \r for a space */
		n = strlen(s);
		if(n > 0 && s[n-1] == '\r')
			s[n-1] = 0;
		lineno++;
		line(s);
	}
	if(incomment)
		error("a /* with no */");
	free(buf);
	lineno = 0;
}

static vlong
jumpdisp(Frag *f)
{
	return symaddr(f->target.add) + f->target.off - (f->addr + f->size);
}

/* lay each section's fragments out, again until no jump has to grow: every jump starts short */
void
lay(void)
{
	Sect *s;
	Frag *f;
	vlong addr, pad;
	int changed;
	Sym *t;

	for(s = sects; s != nil; s = s->next)
		for(f = s->first; f != nil; f = f->next){
			if(f->kind != Fjump)
				continue;
			t = f->target.add;
			if(t == nil || f->target.sub != nil || f->target.spec != Snone || t->sect != s || t->global)
				f->big = 1;
		}
	do{
		for(s = sects; s != nil; s = s->next){
			addr = 0;
			for(f = s->first; f != nil; f = f->next){
				f->addr = addr;
				switch(f->kind){
				case Fdata:
				case Fzero:
					f->size = f->len;
					break;
				case Fjump:
					f->size = arch->jumpsize(f);
					break;
				case Falign:
					pad = -addr & (f->align-1);
					if(f->max != 0 && pad > f->max)
						pad = 0;
					f->size = pad;
					break;
				}
				addr += f->size;
			}
			s->size = addr;
		}
		changed = 0;
		for(s = sects; s != nil; s = s->next)
			for(f = s->first; f != nil; f = f->next)
				if(f->kind == Fjump && !f->big && (jumpdisp(f) < -128 || jumpdisp(f) > 127)){
					f->big = 1;
					changed = 1;
				}
	}while(changed);
}

static void
usage(void)
{
	fprint(2, "usage: as [-t x86_64|arm64] [-o file.o] [file.s ...]\n");
	exits("usage");
}

static char*
outname(char *in)
{
	char *p, *o;
	int n;

	p = strrchr(in, '/');
	p = p != nil ? p+1 : in;
	n = strlen(p);
	if(n < 3 || p[n-2] != '.' || (p[n-1] != 's' && p[n-1] != 'S'))
		return nil;
	o = estrdup(p);
	o[n-1] = 'o';
	return o;
}

void
main(int argc, char *argv[])
{
	char *out, *t;
	uchar *obj;
	vlong n;
	int fd, i;

	out = nil;
	ARGBEGIN{
	case 'o':
		out = EARGF(usage());
		break;
	case 't':
		t = EARGF(usage());
		if(strcmp(t, "x86_64") == 0 || strcmp(t, "amd64") == 0)
			arch = &amd64;
		else if(strcmp(t, "arm64") == 0 || strcmp(t, "aarch64") == 0)
			arch = &arm64;
		else
			fatal("-t %s: not a machine this knows", t);
		break;
	default:
		usage();
	}ARGEND
	if(out == nil){
		if(argc != 1 || (out = outname(argv[0])) == nil){
			fprint(2, "as: -o is needed unless there's one file.s\n");
			usage();
		}
	}
	cursect = newsect(".text", SHT_PROGBITS, SHF_ALLOC|SHF_EXECINSTR);
	cursect->align = arch->textalign;
	if(argc == 0)
		assemble("-");
	for(i = 0; i < argc; i++)
		assemble(argv[i]);
	for(i = 0; i < nfwd; i++)
		if(fwd[i].sym->sect == nil){
			filename = fwd[i].file;
			lineno = fwd[i].line;
			error("%df: no label after it", atoi(fwd[i].sym->name+1));
		}
	lineno = 0;
	if(nerr)
		exits("errors");
	lay();
	settle();
	if(nerr)
		exits("errors");
	obj = elfwrite(&n);
	if(nerr)
		exits("errors");
	fd = create(out, OWRITE, 0666);
	if(fd < 0)
		fatal("can't create %s: %r", out);
	if(write(fd, obj, n) != n)
		fatal("can't write %s: %r", out);
	close(fd);
	exits(nil);
}
