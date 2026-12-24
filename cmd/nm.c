#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * nm [-agnu] file...: the symbols of ELF objects and programs, and of
 * the members of archives of them (ar(1)'s), shown as llvm-nm shows
 * them, which the kernel's symbol table is made from (tools/ccbuild.py's
 * build: N14). Each is "ADDRESS TYPE NAME", the address 16 hex digits
 * (spaces if it's undefined) and the type llvm-nm's letter
 * (llvm-nm.cpp's getNMTypeChar): w (or v, an object's) for a weak
 * symbol, W or V if it's defined; U undefined; C common; i an indirect
 * function's; a absolute; then by its section, t code, b no bits, d
 * written, r read only, N debugging, n the rest; a global's capital. A
 * section's and a file's symbols, and AArch64's mapping symbols ($x,
 * $d), aren't shown but with -a. Sorted by name, or with -n the
 * undefined first, then by address and name; then, as llvm-nm's are,
 * by size (and those of one name and size by address). -g: only
 * globals; -u: only the undefined.
 */

enum {
	Hdr	= 60,		/* an archive member's header */

	/* ELF (the System V ABI's gABI, chapter 4) */
	Ehsize	= 64,
	Shsize	= 64,
	Symsize	= 24,
	EM_AARCH64 = 183,
	SHT_SYMTAB = 2,
	SHT_NOBITS = 8,
	SHF_WRITE = 1,
	SHF_ALLOC = 2,
	SHF_EXECINSTR = 4,
	SHN_UNDEF = 0,
	SHN_ABS = 0xfff1,
	SHN_COMMON = 0xfff2,
	STB_LOCAL = 0,
	STB_GLOBAL = 1,
	STB_WEAK = 2,
	STB_GNU_UNIQUE = 10,
	STT_OBJECT = 1,
	STT_SECTION = 3,
	STT_FILE = 4,
	STT_GNU_IFUNC = 10,
};

typedef struct Sym Sym;
struct Sym {
	u64	value;
	u64	size;
	int	type;
	char	*name;
	int	undef;
	int	index;		/* in the symbol table: what's left to order ties */
};

static int	aflag, gflag, nflag, uflag;
static Biobuf	out;
static int	status;

static void
usage(void)
{
	fprint(2, "usage: nm [-agnu] file...\n");
	exits("usage");
}

static void
warn(char *file, char *what)
{
	Bflush(&out);
	fprint(2, "nm: %s: %s\n", file, what);
	if(strcmp(what, "no symbols") != 0)	/* llvm-nm's warning, not an error */
		status = 1;
}

static uchar*
readall(char *path, vlong *size)
{
	Dir d;
	uchar *b;
	vlong n, got;
	long r;
	int fd;

	if(dirstat(path, &d) < 0 || (fd = open(path, OREAD)) < 0)
		return nil;
	n = d.length;
	if((b = malloc(n + 1)) == nil)
		sysfatal("nm: %s: out of memory", path);
	for(got = 0; got < n; got += r)
		if((r = read(fd, b + got, n - got > 65536 ? 65536 : n - got)) <= 0){
			free(b);
			close(fd);
			return nil;
		}
	close(fd);
	*size = n;
	return b;
}

static u64
get(uchar *p, int n)
{
	u64 v;

	v = 0;
	while(n-- > 0)
		v = v<<8 | p[n];
	return v;
}

static int
byname(const void *a, const void *b)
{
	const Sym *x, *y;
	int c;

	x = a;
	y = b;
	if((c = strcmp(x->name, y->name)) != 0)
		return c;
	if(x->size != y->size)
		return x->size < y->size ? -1 : 1;
	if(x->value != y->value)
		return x->value < y->value ? -1 : 1;
	return x->index - y->index;
}

static int
byaddr(const void *a, const void *b)
{
	const Sym *x, *y;
	int c;

	x = a;
	y = b;
	if(x->undef != y->undef)
		return y->undef - x->undef;
	if(x->value != y->value)
		return x->value < y->value ? -1 : 1;
	if((c = strcmp(x->name, y->name)) != 0)
		return c;
	if(x->size != y->size)
		return x->size < y->size ? -1 : 1;
	return x->index - y->index;
}

/* llvm-nm's letter for a symbol (sym), the file's section headers at sh */
static int
letter(uchar *sym, uchar *sh, int shnum, char *shstr, u64 shstrsize)
{
	int bind, type, shndx, c;
	u64 flags, name;
	uchar *s;

	bind = sym[4] >> 4;
	type = sym[4] & 0xf;
	shndx = get(sym + 6, 2);
	if(bind == STB_WEAK){
		c = type == STT_OBJECT ? 'v' : 'w';
		return shndx != SHN_UNDEF ? c - 'a' + 'A' : c;
	}
	if(shndx == SHN_UNDEF)
		return 'U';
	if(shndx == SHN_COMMON)
		return 'C';
	if(type == STT_GNU_IFUNC)
		return 'i';
	if(shndx == SHN_ABS)
		c = 'a';
	else if(bind == STB_GNU_UNIQUE)
		return 'u';
	else if(bind != STB_GLOBAL && bind != STB_LOCAL)
		return '?';
	else if(shndx >= shnum)
		c = '?';
	else{
		s = sh + shndx*Shsize;
		flags = get(s + 8, 8);
		name = get(s, 4);
		if(flags & SHF_EXECINSTR)
			c = 't';
		else if(get(s + 4, 4) == SHT_NOBITS)
			c = 'b';
		else if(flags & SHF_ALLOC)
			c = flags & SHF_WRITE ? 'd' : 'r';
		else if(shstr != nil && name < shstrsize && strncmp(shstr + name, ".debug", 6) == 0)
			c = 'N';
		else if(!(flags & SHF_WRITE))
			c = 'n';
		else
			c = '?';
	}
	if(bind != STB_LOCAL && c >= 'a' && c <= 'z')
		c += 'A' - 'a';
	return c;
}

/* an ELF file's symbols, sorted and shown; what's wrong with it, or nil */
static char*
elf(uchar *p, vlong size)
{
	uchar *sh, *sym, *e, *ssh;
	u64 shoff, off, tsize, link, stroff, strsize, name, shstroff, shstrsize;
	char *shstr, *str;
	int i, shnum, shstrndx, n, machine, type, undef, any;
	Sym *syms;

	if(size < Ehsize || memcmp(p, "\177ELF", 4) != 0)
		return "not an ELF object or an archive";
	if(p[4] != 2 || p[5] != 1)
		return "not a little-endian ELF64 object";
	machine = get(p + 0x12, 2);
	shoff = get(p + 0x28, 8);
	shnum = get(p + 0x3c, 2);
	shstrndx = get(p + 0x3e, 2);
	if(shoff > (u64)size || (u64)shnum > (size - shoff) / Shsize)
		return "section headers out of the file";
	sh = p + shoff;
	shstr = nil;
	shstrsize = 0;
	if(shstrndx < shnum){
		shstroff = get(sh + shstrndx*Shsize + 0x18, 8);
		shstrsize = get(sh + shstrndx*Shsize + 0x20, 8);
		if(shstroff <= (u64)size && shstrsize <= size - shstroff)
			shstr = (char*)p + shstroff;
	}
	for(i = 0; i < shnum; i++)
		if(get(sh + i*Shsize + 4, 4) == SHT_SYMTAB)
			break;
	if(i == shnum)
		return "no symbols";
	ssh = sh + i*Shsize;
	off = get(ssh + 0x18, 8);
	tsize = get(ssh + 0x20, 8);
	link = get(ssh + 0x28, 4);
	if(link >= (u64)shnum || off > (u64)size || tsize > size - off)
		return "a symbol table out of the file";
	stroff = get(sh + link*Shsize + 0x18, 8);
	strsize = get(sh + link*Shsize + 0x20, 8);
	if(stroff > (u64)size || strsize > size - stroff)
		return "a string table out of the file";
	n = tsize / Symsize;
	if((syms = malloc((n + 1) * sizeof syms[0])) == nil)
		sysfatal("nm: out of memory");
	n = 0;
	any = 0;
	e = p + off + tsize / Symsize * Symsize;
	for(sym = p + off + Symsize; sym < e; sym += Symsize){	/* the first is the null symbol */
		name = get(sym, 4);
		if(name >= strsize || memchr(p + stroff + name, 0, strsize - name) == nil){
			free(syms);
			return "a symbol's name out of its table";
		}
		str = (char*)p + stroff + name;
		type = sym[4] & 0xf;
		if(type == STT_SECTION && (i = get(sym + 6, 2)) < shnum && shstr != nil
		&& (name = get(sh + i*Shsize, 4)) < shstrsize && memchr(shstr + name, 0, shstrsize - name) != nil)
			str = shstr + name;		/* its section's name, as llvm-nm -a shows it */
		if(!aflag && (type == STT_SECTION || type == STT_FILE))
			continue;
		if(!aflag && machine == EM_AARCH64 && (strncmp(str, "$x", 2) == 0 || strncmp(str, "$d", 2) == 0))
			continue;
		any = 1;
		if(gflag && sym[4] >> 4 == STB_LOCAL)
			continue;
		undef = get(sym + 6, 2) == SHN_UNDEF;
		if(uflag && !undef)
			continue;
		syms[n].value = get(sym + 8, 8);
		syms[n].size = get(sym + 16, 8);
		syms[n].type = letter(sym, sh, shnum, shstr, shstrsize);
		syms[n].name = str;
		syms[n].undef = undef;
		syms[n].index = n;
		n++;
	}
	qsort(syms, n, sizeof syms[0], nflag ? byaddr : byname);
	for(i = 0; i < n; i++){
		if(syms[i].type == 'U' || syms[i].type == 'w' || syms[i].type == 'v')
			Bprint(&out, "%16s %c %s\n", "", syms[i].type, syms[i].name);
		else
			Bprint(&out, "%016llx %c %s\n", (uvlong)syms[i].value, syms[i].type, syms[i].name);
	}
	free(syms);
	return any ? nil : "no symbols";
}

/* each member of an archive, as a file of its own, its name first */
static void
archive(char *file, uchar *a, vlong size)
{
	uchar *h;
	char *names, *e, *err, name[17], what[256];
	vlong off, n, namesize;
	int i;

	names = nil;
	namesize = 0;
	for(off = 8; off + Hdr <= size; off += Hdr + n + (n & 1)){
		h = a + off;
		n = strtol((char*)h + 48, nil, 10);
		if(n < 0 || n > size - off - Hdr){
			warn(file, "a member out of the file");
			return;
		}
		if(memcmp(h, "/ ", 2) == 0)
			continue;
		if(memcmp(h, "// ", 3) == 0){
			names = (char*)h + Hdr;
			namesize = n;
			continue;
		}
		if(h[0] == '/' && names != nil){
			i = strtol((char*)h + 1, nil, 10);
			if(i < 0 || i >= namesize || (e = memchr(names + i, '/', namesize - i)) == nil){
				warn(file, "a long name out of its table");
				return;
			}
			snprint(what, sizeof what, "%s(%.*s)", file, (int)(e - (names + i)), names + i);
			Bprint(&out, "\n%.*s:\n", (int)(e - (names + i)), names + i);
		}else{
			memmove(name, h, 16);
			name[16] = 0;
			if((e = strchr(name, '/')) != nil)
				*e = 0;
			snprint(what, sizeof what, "%s(%s)", file, name);
			Bprint(&out, "\n%s:\n", name);
		}
		if((err = elf(h + Hdr, n)) != nil && strcmp(err, "not an ELF object or an archive") != 0)
			warn(what, err);
	}
}

static void
nm(char *file, int several)
{
	uchar *p;
	vlong size;
	char *err;

	if((p = readall(file, &size)) == nil){
		Bflush(&out);
		fprint(2, "nm: can't open %s: %r\n", file);
		status = 1;
		return;
	}
	if(size >= 8 && memcmp(p, "!<arch>\n", 8) == 0)
		archive(file, p, size);
	else{
		if(several)
			Bprint(&out, "\n%s:\n", file);
		if((err = elf(p, size)) != nil)
			warn(file, err);
	}
	free(p);
}

void
main(int argc, char **argv)
{
	int i;

	ARGBEGIN{
	case 'a':
		aflag = 1;
		break;
	case 'g':
		gflag = 1;
		break;
	case 'n':
		nflag = 1;
		break;
	case 'u':
		uflag = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc == 0)
		usage();
	Binit(&out, 1, OWRITE);
	for(i = 0; i < argc; i++)
		nm(argv[i], argc > 1);
	Bterm(&out);
	exits(status ? "errors" : nil);
}
