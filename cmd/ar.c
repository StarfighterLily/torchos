#include <u.h>
#include <libc.h>

/*
 * ar rcs archive file...: a library, as ld(1) reads one, made afresh of
 * the files in the order given; ar t archive: its members' names. The
 * archive is the same, byte for byte, as LLVM's llvm-ar rcs makes of the
 * same objects (D18), which is what the build uses: GNU's format, every
 * date, owner and group 0 and every mode 644, so that making it twice
 * gives the same bytes; first the symbol table, "/", each defined global
 * symbol of each member's ELF symbol table in order with the offset of
 * its member's header (big-endian, as GNU's is), then "//", the names of
 * 16 bytes or more, each ending "/\n", which a header names as "/OFFSET".
 * A symbol is one llvm-ar lists (ArchiveWriter.cpp's isArchiveSymbol):
 * not local, not undefined, not a section's or a file's. A file that
 * isn't an ELF object is a member with no symbols, as llvm-ar has it.
 */

enum {
	Hdr	= 60,		/* a member's header */
	Short	= 16,		/* a name this long or longer goes in "//" */

	/* ELF (the System V ABI's gABI, chapter 4) */
	Ehsize	= 64,
	Shsize	= 64,
	Symsize	= 24,
	SHT_SYMTAB = 2,
	SHN_UNDEF = 0,
	STB_LOCAL = 0,
	STT_SECTION = 3,
	STT_FILE = 4,
};

typedef struct File File;
struct File {
	char	*path;
	char	*name;		/* the member's: the path's last element */
	uchar	*data;
	vlong	size;
	char	**syms;
	int	nsym;
	vlong	off;		/* of its header in the archive */
	vlong	longname;	/* in "//", or -1 */
};

static void
usage(void)
{
	fprint(2, "usage: ar rcs archive file...\n       ar t archive\n");
	exits("usage");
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
		sysfatal("ar: can't open %s: %r", path);
	n = d.length;
	if((b = malloc(n + 1)) == nil)
		sysfatal("ar: %s: out of memory", path);
	for(got = 0; got < n; got += r)
		if((r = read(fd, b + got, n - got > 65536 ? 65536 : n - got)) <= 0)
			sysfatal("ar: error reading %s: %r", path);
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

/* the member's defined global symbols, in its symbol table's order */
static void
symbols(File *f)
{
	uchar *p, *sh, *sym, *e;
	u64 shoff, off, size, link, stroff, strsize, name;
	int i, shnum, n;

	p = f->data;
	if(f->size < Ehsize || memcmp(p, "\177ELF", 4) != 0 || p[4] != 2 || p[5] != 1)
		return;		/* not a little-endian ELF64 object: llvm-ar gives such a member no symbols */
	shoff = get(p + 0x28, 8);
	shnum = get(p + 0x3c, 2);
	if(shoff > (u64)f->size || (u64)shnum > (f->size - shoff) / Shsize)
		sysfatal("ar: %s: section headers out of the file", f->path);
	for(i = 0; i < shnum; i++){
		sh = p + shoff + i*Shsize;
		if(get(sh + 4, 4) != SHT_SYMTAB)
			continue;
		off = get(sh + 0x18, 8);
		size = get(sh + 0x20, 8);
		link = get(sh + 0x28, 4);
		if(link >= (u64)shnum || off > (u64)f->size || size > f->size - off)
			sysfatal("ar: %s: a symbol table out of the file", f->path);
		stroff = get(p + shoff + link*Shsize + 0x18, 8);
		strsize = get(p + shoff + link*Shsize + 0x20, 8);
		if(stroff > (u64)f->size || strsize > f->size - stroff)
			sysfatal("ar: %s: a string table out of the file", f->path);
		n = size / Symsize;
		if((f->syms = malloc(n * sizeof f->syms[0])) == nil)
			sysfatal("ar: out of memory");
		e = p + off + n*Symsize;
		for(sym = p + off + Symsize; sym < e; sym += Symsize){	/* the first is the null symbol */
			if(sym[4] >> 4 == STB_LOCAL || get(sym + 6, 2) == SHN_UNDEF)
				continue;
			if((sym[4] & 0xf) == STT_SECTION || (sym[4] & 0xf) == STT_FILE)
				continue;
			name = get(sym, 4);
			if(name >= strsize || memchr(p + stroff + name, 0, strsize - name) == nil)
				sysfatal("ar: %s: a symbol's name out of its table", f->path);
			f->syms[f->nsym++] = (char*)p + stroff + name;
		}
		return;
	}
}

static void
put(int fd, void *b, vlong n)
{
	if(write(fd, b, n) != n)
		sysfatal("ar: write: %r");
}

/* a header: name 16, date 12, owner 6, group 6, mode 8, size 10, then `\n; blank fields are spaces */
static void
header(int fd, char *name, char *date, char *id, char *mode, vlong size)
{
	char h[Hdr+1];

	snprint(h, sizeof h, "%-16s%-12s%-6s%-6s%-8s%-10lld`\n", name, date, id, id, mode, size);
	put(fd, h, Hdr);
}

static void
be32(uchar *p, u32 v)
{
	p[0] = v>>24;
	p[1] = v>>16;
	p[2] = v>>8;
	p[3] = v;
}

static void
create1(char *archive, File *f, int nf)
{
	uchar *tab, *t;
	char *names, name[Short+1];
	vlong tabsize, namesize, off, n;
	int i, j, nsym, fd;

	nsym = 0;
	tabsize = 4;
	for(i = 0; i < nf; i++){
		nsym += f[i].nsym;
		for(j = 0; j < f[i].nsym; j++)
			tabsize += 4 + strlen(f[i].syms[j]) + 1;
	}
	tabsize += tabsize & 1;		/* to 2, with a NUL */
	namesize = 0;
	for(i = 0; i < nf; i++){
		f[i].longname = -1;
		if(strlen(f[i].name) >= Short || strchr(f[i].name, '/') != nil){
			f[i].longname = namesize;
			namesize += strlen(f[i].name) + 2;
		}
	}
	off = 8 + Hdr + tabsize;
	if(namesize > 0)
		off += Hdr + namesize + (namesize & 1);
	for(i = 0; i < nf; i++){
		f[i].off = off;
		off += Hdr + f[i].size + (f[i].size & 1);
	}
	if((tab = mallocz(tabsize, 1)) == nil || (names = malloc(namesize + 2)) == nil)
		sysfatal("ar: out of memory");
	be32(tab, nsym);
	t = tab + 4;
	for(i = 0; i < nf; i++)
		for(j = 0; j < f[i].nsym; j++, t += 4)
			be32(t, f[i].off);
	for(i = 0; i < nf; i++)
		for(j = 0; j < f[i].nsym; j++){
			n = strlen(f[i].syms[j]) + 1;
			memmove(t, f[i].syms[j], n);
			t += n;
		}
	n = 0;
	for(i = 0; i < nf; i++)
		if(f[i].longname >= 0)
			n += snprint(names + n, namesize + 2 - n, "%s/\n", f[i].name);

	if((fd = create(archive, OWRITE, 0666)) < 0)
		sysfatal("ar: can't create %s: %r", archive);
	put(fd, "!<arch>\n", 8);
	header(fd, "/", "0", "0", "0", tabsize);
	put(fd, tab, tabsize);
	if(namesize > 0){
		header(fd, "//", "", "", "", namesize);
		if(namesize & 1)
			names[namesize++] = '\n';
		put(fd, names, namesize);
	}
	for(i = 0; i < nf; i++){
		if(f[i].longname >= 0)
			snprint(name, sizeof name, "/%lld", f[i].longname);
		else
			snprint(name, sizeof name, "%s/", f[i].name);
		header(fd, name, "0", "0", "644", f[i].size);
		put(fd, f[i].data, f[i].size);
		if(f[i].size & 1)
			put(fd, "\n", 1);
	}
	close(fd);
}

/* the members' names, the long ones from "//" */
static void
list(char *archive)
{
	uchar *a, *h;
	char *names, *e, name[Short+1];
	vlong size, off, n, namesize;
	int i;

	a = readall(archive, &size);
	if(size < 8 || memcmp(a, "!<arch>\n", 8) != 0)
		sysfatal("ar: %s: not an archive", archive);
	names = nil;
	namesize = 0;
	for(off = 8; off + Hdr <= size; off += Hdr + n + (n & 1)){
		h = a + off;
		n = strtol((char*)h + 48, nil, 10);
		if(n < 0 || n > size - off - Hdr)
			sysfatal("ar: %s: a member out of the file", archive);
		if(memcmp(h, "/ ", 2) == 0)
			continue;
		if(memcmp(h, "// ", 3) == 0){
			names = (char*)h + Hdr;
			namesize = n;
			continue;
		}
		if(h[0] == '/' && names != nil){
			i = strtol((char*)h + 1, nil, 10);
			if(i < 0 || i >= namesize || (e = memchr(names + i, '/', namesize - i)) == nil)
				sysfatal("ar: %s: a long name out of its table", archive);
			print("%.*s\n", (int)(e - (names + i)), names + i);
			continue;
		}
		memmove(name, h, Short);
		name[Short] = 0;
		if((e = strchr(name, '/')) != nil)
			*e = 0;
		print("%s\n", name);
	}
}

void
main(int argc, char **argv)
{
	File *f;
	char *p;
	int i, nf;

	if(argc < 3)
		usage();
	if(strcmp(argv[1], "t") == 0){
		if(argc != 3)
			usage();
		list(argv[2]);
		exits(nil);
	}
	if(strcmp(argv[1], "rcs") != 0 && strcmp(argv[1], "rc") != 0)
		usage();
	nf = argc - 3;
	if((f = mallocz((nf + 1) * sizeof f[0], 1)) == nil)
		sysfatal("ar: out of memory");
	for(i = 0; i < nf; i++){
		f[i].path = argv[i + 3];
		p = strrchr(f[i].path, '/');
		f[i].name = p != nil ? p + 1 : f[i].path;
		f[i].data = readall(f[i].path, &f[i].size);
		symbols(&f[i]);
	}
	create1(argv[2], f, nf);
	exits(nil);
}
