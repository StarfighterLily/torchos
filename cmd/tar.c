#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * tar c|t|x[vz][f archive] [names...]: archives in the ustar format, so
 * that another system's tar reads them (Flare's tar). c writes the files
 * named, and directories with all that's in them; t lists what's in an
 * archive; x takes it out. The archive is the output or the input, or
 * the file after f. z: through gzip or gunzip. v: say what's done, on
 * the error output. Names are kept, and taken out, without a leading /,
 * and one with .. in it isn't taken out. Names too long for ustar are
 * written the way POSIX has since (pax), and read that way or GNU's.
 */

enum {
	Block	= 512,
	Maxlong	= 64*1024,	/* a pax header or a GNU long name */

	/* a header's fields, where they are and how long */
	Hname	= 0,
	Nname	= 100,
	Hmode	= 100,
	Huid	= 108,
	Hgid	= 116,
	Hsize	= 124,
	Nsize	= 12,
	Hmtime	= 136,
	Nmtime	= 12,
	Hsum	= 148,
	Nsum	= 8,
	Htype	= 156,
	Hmagic	= 257,
	Huname	= 265,
	Hgname	= 297,
	Nuname	= 32,
	Hprefix	= 345,
	Nprefix	= 155,
};

typedef struct Up Up;
struct Up {
	Up	*up;
	u16	type;
	u32	dev;
	u64	path;
};

/* a directory taken out: its time and permissions are set when all that's in it has been */
typedef struct Later Later;
struct Later {
	Later	*next;
	char	*name;
	u32	mode;
	u32	mtime;
};

/* what comes next in an archive */
typedef struct Item Item;
struct Item {
	char	*name;		/* malloc'd */
	int	type;
	u32	mode;
	u32	mtime;
	vlong	size;
};

static int mode, verbose;
static int bad;			/* something went wrong, but the rest can go on */
static Biobuf out;		/* c: the archive; t: what's in it */
static int in;			/* t, x: the archive */
static uchar ibuf[20*Block];
static long ipos, ilen;
static Dir self;		/* the archive, not to go into itself */
static int haveself;
static char **only;
static int nonly;
static Later *later;
static int filter = -1;		/* gzip's pid, or gunzip's */

static noreturn void
fatal(char *what)
{
	Bflush(&out);
	fprint(2, "tar: %s\n", what);
	exits("failed");
}

static void
fail(char *name)
{
	fprint(2, "tar: %s: %r\n", name);
	bad = 1;
}

static void
refuse(char *name, char *why)
{
	fprint(2, "tar: %s: %s\n", name, why);
	bad = 1;
}

static void*
emalloc(usize n)
{
	void *p;

	if((p = malloc(n)) == nil)
		fatal("out of memory");
	return p;
}

/* a block of the archive, where it is in ibuf; nil at its end */
static uchar*
get(void)
{
	uchar *p;
	long n;

	if(ipos == ilen){
		ipos = ilen = 0;
		while(ilen < (long)sizeof ibuf){
			n = read(in, ibuf + ilen, sizeof ibuf - ilen);
			if(n < 0){
				Bflush(&out);
				fprint(2, "tar: reading the archive: %r\n");
				exits("failed");
			}
			ilen += n;
			/* whole blocks are enough to go on with, however few */
			if(n == 0 || ilen % Block == 0)
				break;
		}
		if(ilen == 0)
			return nil;
	}
	if(ilen - ipos < Block)
		fatal("the archive ends inside a block");
	p = ibuf + ipos;
	ipos += Block;
	return p;
}

static void
put(void *v, long n)
{
	if(Bwrite(&out, v, n) != n){
		fprint(2, "tar: writing the archive: %r\n");
		exits("failed");
	}
}

static void
pad(vlong n)
{
	static uchar zero[Block];

	if(n % Block != 0)
		put(zero, Block - n % Block);
}

static uint
checksum(uchar *h)
{
	uint sum;

	sum = 0;
	for(int i = 0; i < Block; i++)
		sum += i >= Hsum && i < Hsum+Nsum ? ' ' : h[i];
	return sum;
}

/* an octal field: n-1 digits and a 0 */
static void
oct(uchar *f, int n, u64 v)
{
	f[--n] = 0;
	while(n-- > 0){
		f[n] = '0' + (v & 7);
		v >>= 3;
	}
}

/* a number: octal, or, with the first bit set, the rest of the bytes' (GNU's, for a large one) */
static u64
unoct(uchar *f, int n)
{
	u64 v;

	v = 0;
	if(f[0] & 0x80){
		v = f[0] & 0x7F;
		while(--n > 0)
			v = v<<8 | *++f;
		return v;
	}
	while(n > 0 && *f == ' '){
		f++;
		n--;
	}
	while(n-- > 0 && *f >= '0' && *f <= '7')
		v = v<<3 | (*f++ - '0');
	return v;
}

/*
 * c
 */

static void
header(char *name, char *prefix, int type, u32 perm, vlong size, u32 mtime, char *uid, char *gid)
{
	uchar h[Block];

	memset(h, 0, sizeof h);
	memmove(h + Hname, name, strlen(name) < Nname ? strlen(name) : Nname);
	memmove(h + Hprefix, prefix, strlen(prefix));
	oct(h + Hmode, 8, perm);
	oct(h + Huid, 8, 0);
	oct(h + Hgid, 8, 0);
	oct(h + Hsize, Nsize, size);
	oct(h + Hmtime, Nmtime, mtime);
	h[Htype] = type;
	memmove(h + Hmagic, "ustar\0" "00", 8);
	strecpy((char*)h + Huname, (char*)h + Huname + Nuname, uid);
	strecpy((char*)h + Hgname, (char*)h + Hgname + Nuname, gid);
	oct(h + Hsum, 7, checksum(h));
	h[Hsum+7] = ' ';
	put(h, sizeof h);
}

/* a pax record: its own length, a space, key=value, a newline */
static char*
record(char *key, char *value)
{
	char *s;
	int n, k;

	n = strlen(key) + strlen(value) + 3;
	for(k = 1; k < n + k; k++){
		s = smprint("%d %s=%s\n", n + k, key, value);
		if(s == nil)
			fatal("out of memory");
		if((int)strlen(s) == n + k)
			return s;
		free(s);
	}
	return nil;
}

static void
headers(char *name, int type, Dir *d, vlong size)
{
	char prefix[Nprefix+1], *cut, *path, *len, buf[32];
	long n;

	prefix[0] = 0;
	n = strlen(name);
	cut = name;
	if(n > Nname){
		/* the first / that leaves few enough after it, but not the last character */
		cut = strchr(name + n - Nname - 1, '/');
		if(cut == nil || cut[1] == 0 || cut - name > Nprefix || cut == name)
			cut = nil;
		else{
			memmove(prefix, name, cut - name);
			prefix[cut - name] = 0;
			cut++;
		}
	}
	path = len = nil;
	if(cut == nil)
		path = record("path", name);
	if(size >= 1LL<<33){
		snprint(buf, sizeof buf, "%lld", size);
		len = record("size", buf);
	}
	if(path != nil || len != nil){
		n = (path != nil ? strlen(path) : 0) + (len != nil ? strlen(len) : 0);
		header("PaxHeader", "", 'x', 0644, n, d->mtime, d->uid, d->gid);
		if(path != nil)
			put(path, strlen(path));
		if(len != nil)
			put(len, strlen(len));
		pad(n);
		free(path);
		free(len);
	}
	header(cut != nil ? cut : name, prefix, type, d->mode & 0777, size < 1LL<<33 ? size : 0, d->mtime, d->uid, d->gid);
}

static int
cmpname(const void *a, const void *b)
{
	return strcmp(((Dir*)a)->name, ((Dir*)b)->name);
}

static void
addfile(char *path, int fd, vlong size)
{
	static uchar buf[16*Block];
	vlong left;
	long n, want;

	/* as many bytes as the header says, whatever */
	n = 1;
	for(left = size; left > 0; left -= n){
		want = left < (vlong)sizeof buf ? left : (long)sizeof buf;
		n = read(fd, buf, want);
		if(n <= 0){
			if(n < 0)
				fail(path);
			else
				refuse(path, "shorter than it was");
			memset(buf, 0, sizeof buf);
			for(; left > 0; left -= n){
				n = left < (vlong)sizeof buf ? left : (long)sizeof buf;
				put(buf, n);
			}
			break;
		}
		put(buf, n);
	}
	pad(size);
}

static void
add(char *path, Up *up)
{
	Dir d, *e;
	Up me;
	char *name, *s;
	long n;
	int fd, isdir;

	if((fd = open(path, OREAD)) < 0 || dirfstat(fd, &d) < 0){
		fail(path);
		if(fd >= 0)
			close(fd);
		return;
	}
	if(haveself && d.type == self.type && d.dev == self.dev && d.qid.path == self.qid.path){
		refuse(path, "is the archive");
		close(fd);
		return;
	}
	me.up = up;
	me.type = d.type;
	me.dev = d.dev;
	me.path = d.qid.path;
	isdir = (d.mode & DMDIR) != 0;
	for(; isdir && up != nil; up = up->up)
		if(up->type == me.type && up->dev == me.dev && up->path == me.path){
			refuse(path, "is a directory it's in");
			close(fd);
			return;
		}
	for(name = path; *name == '/'; name++)
		;
	if(*name != 0){
		s = smprint("%s%s", name, isdir && name[strlen(name)-1] != '/' ? "/" : "");
		if(s == nil)
			fatal("out of memory");
		headers(s, isdir ? '5' : '0', &d, isdir ? 0 : d.length);
		if(verbose)
			fprint(2, "a %s\n", s);
		free(s);
	}
	if(!isdir){
		addfile(path, fd, d.length);
		close(fd);
		return;
	}
	n = dirread(fd, &e);
	close(fd);
	if(n < 0){
		fail(path);
		return;
	}
	qsort(e, n, sizeof e[0], cmpname);
	for(long i = 0; i < n; i++){
		if(i > 0 && strcmp(e[i].name, e[i-1].name) == 0)
			continue;
		s = smprint("%s%s%s", path, path[strlen(path)-1] == '/' ? "" : "/", e[i].name);
		if(s == nil)
			fatal("out of memory");
		add(s, &me);
		free(s);
	}
	free(e);
}

/*
 * t and x
 */

/* whether a name was asked for: one named, or under one */
static int
wanted(char *name)
{
	char *w;
	long n;

	if(nonly == 0)
		return 1;
	for(int i = 0; i < nonly; i++){
		for(w = only[i]; *w == '/'; w++)
			;
		for(n = strlen(w); n > 0 && w[n-1] == '/'; n--)
			;
		if(strncmp(name, w, n) == 0 && (name[n] == 0 || name[n] == '/'))
			return 1;
	}
	return 0;
}

static void
skip(vlong size)
{
	for(; size > 0; size -= Block)
		if(get() == nil)
			fatal("the archive ends inside a file");
}

/* what a header of a name's or a file's details is followed by, with a 0 after */
static char*
details(vlong size)
{
	uchar *p;
	char *s;
	long n, at;

	if(size > Maxlong)
		fatal("a header is too long");
	s = emalloc(size + 1);
	for(at = 0; at < size; at += n){
		if((p = get()) == nil)
			fatal("the archive ends inside a header");
		n = size - at < Block ? size - at : Block;
		memmove(s + at, p, n);
	}
	s[size] = 0;
	return s;
}

/* the path, size and time in a pax header: each record its length, a space, key=value, a newline */
static void
pax(char *s, vlong size, char **path, vlong *len, vlong *mtime)
{
	char *e, *end, *key, *value;
	long n;

	for(end = s + size; s < end; s = e){
		n = strtol(s, &key, 10);
		if(n <= 0 || n > end - s || *key != ' ' || s[n-1] != '\n')
			fatal("a pax header isn't one");
		e = s + n;
		e[-1] = 0;
		key++;
		if((value = strchr(key, '=')) == nil)
			fatal("a pax header isn't one");
		*value++ = 0;
		if(strcmp(key, "path") == 0){
			free(*path);
			if((*path = strdup(value)) == nil)
				fatal("out of memory");
		}else if(strcmp(key, "size") == 0)
			*len = strtol(value, nil, 10);
		else if(strcmp(key, "mtime") == 0)
			*mtime = strtol(value, nil, 10);
	}
}

/* the next thing in the archive; 0 at its end */
static int
next(Item *it)
{
	char *path, *s;
	vlong len, mtime;
	uchar h[Block], *p;
	long n;

	path = nil;
	len = mtime = -1;
	for(;;){
		if((p = get()) == nil)
			fatal("the archive ends without its end blocks");
		memmove(h, p, Block);
		for(n = 0; n < Block && h[n] == 0; n++)
			;
		if(n == Block){
			/* two blocks of zeros; the second isn't needed */
			free(path);
			return 0;
		}
		if(unoct(h + Hsum, Nsum) != checksum(h))
			fatal("a header's checksum is wrong: not a tar archive?");
		it->type = h[Htype] != 0 ? h[Htype] : '0';
		it->mode = unoct(h + Hmode, 8) & 0777;
		it->size = unoct(h + Hsize, Nsize);
		it->mtime = unoct(h + Hmtime, Nmtime);
		if(it->size < 0)
			fatal("a header's size is wrong");
		if(it->type == 'x'){
			s = details(it->size);
			pax(s, it->size, &path, &len, &mtime);
			free(s);
		}else if(it->type == 'L'){
			free(path);
			path = details(it->size);
		}else if(it->type == 'g' || it->type == 'K')
			skip(it->size);
		else
			break;
	}
	if(len >= 0)
		it->size = len;
	if(mtime >= 0)
		it->mtime = mtime;
	/* what isn't a file has nothing after its header, but may have a length */
	if(it->type >= '1' && it->type <= '6')
		it->size = 0;
	if(it->type == '7')
		it->type = '0';
	if(path == nil){
		s = path = emalloc(Nprefix + 1 + Nname + 1);
		if(memcmp(h + Hmagic, "ustar\0", 6) == 0 && h[Hprefix] != 0){
			s = strecpy(s, s + Nprefix + 1, (char*)h + Hprefix);
			*s++ = '/';
		}
		memmove(s, h + Hname, Nname);
		s[Nname] = 0;
	}
	/* an old tar's directory is a file whose name ends in / */
	n = strlen(path);
	if(it->type == '0' && n > 0 && path[n-1] == '/')
		it->type = '5';
	while(n > 1 && path[n-1] == '/')
		path[--n] = 0;
	for(s = path; *s == '/'; s++)
		;
	memmove(path, s, strlen(s) + 1);
	it->name = path;
	return 1;
}

static void
list(Item *it)
{
	Tm *tm;

	if(verbose){
		tm = gmtime(it->mtime);
		Bprint(&out, "%c%c%c%c %8lld %04d-%02d-%02d %02d:%02d ", it->type == '5' ? 'd' : it->type == '0' ? '-' : '?',
			it->mode & 0400 ? 'r' : '-', it->mode & 0200 ? 'w' : '-', it->mode & 0100 ? 'x' : '-',
			it->size, tm->year, tm->mon + 1, tm->mday, tm->hour, tm->min);
	}
	Bprint(&out, "%s%s\n", it->name, it->type == '5' ? "/" : "");
}

static int
isdir(char *name)
{
	Dir d;

	return dirstat(name, &d) == 0 && (d.mode & DMDIR);
}

/* the directories a name is in, made where they aren't */
static void
mkdirs(char *name)
{
	int fd;

	for(char *s = name; *s != 0; s++){
		if(*s != '/' || s == name)
			continue;
		*s = 0;
		if(!isdir(name) && (fd = create(name, OREAD, DMDIR | 0777)) >= 0)
			close(fd);
		*s = '/';
	}
}

static int
dotdot(char *name)
{
	for(char *s = name; s != nil; s = strchr(s, '/')){
		if(*s == '/')
			s++;
		if(s[0] == '.' && s[1] == '.' && (s[2] == 0 || s[2] == '/'))
			return 1;
	}
	return 0;
}

static void
mkdir(Item *it)
{
	Later *l;
	int fd;

	if(!isdir(it->name)){
		/* writable till it's full */
		if((fd = create(it->name, OREAD, DMDIR | 0700 | it->mode)) < 0){
			fail(it->name);
			return;
		}
		close(fd);
	}
	l = emalloc(sizeof *l);
	l->name = it->name;
	it->name = nil;
	l->mode = it->mode;
	l->mtime = it->mtime;
	l->next = later;
	later = l;
}

/* the last first, so that a directory's is set after what's in it */
static void
finishdirs(void)
{
	Dir d;

	for(; later != nil; later = later->next){
		nulldir(&d);
		d.mode = DMDIR | later->mode;
		d.mtime = later->mtime;
		if(dirwstat(later->name, &d) < 0)
			fail(later->name);
	}
}

static void
extract(Item *it)
{
	Dir d;
	uchar *p;
	vlong left;
	long n;
	int fd;

	mkdirs(it->name);
	if(it->type == '5'){
		mkdir(it);
		return;
	}
	fd = create(it->name, OWRITE, 0600 | it->mode);
	/* one that's there and can't be written is replaced */
	if(fd < 0 && !isdir(it->name) && remove(it->name) == 0)
		fd = create(it->name, OWRITE, 0600 | it->mode);
	if(fd < 0)
		fail(it->name);
	for(left = it->size; left > 0; left -= n){
		if((p = get()) == nil)
			fatal("the archive ends inside a file");
		n = left < Block ? left : Block;
		/* as much at a time as there is together */
		while(n < left && n % Block == 0 && ilen - ipos >= Block){
			ipos += Block;
			n += left - n < Block ? left - n : Block;
		}
		if(fd >= 0 && write(fd, p, n) != n){
			fail(it->name);
			close(fd);
			fd = -1;
		}
	}
	if(fd < 0)
		return;
	nulldir(&d);
	d.mode = it->mode;
	d.mtime = it->mtime;
	if(dirfwstat(fd, &d) < 0)
		fail(it->name);
	close(fd);
}

static void
each(void)
{
	Item it;
	int want;

	while(next(&it)){
		want = wanted(it.name);
		if(want && mode == 't')
			list(&it);
		if(want && mode == 'x'){
			if(it.type != '0' && it.type != '5')
				refuse(it.name, "not a file or a directory");
			else if(it.name[0] == 0 || dotdot(it.name))
				refuse(it.name[0] != 0 ? it.name : "(no name)", "not a name to take out");
			else{
				if(verbose)
					fprint(2, "x %s%s\n", it.name, it.type == '5' ? "/" : "");
				extract(&it);
				free(it.name);
				continue;
			}
		}
		skip(it.size);
		free(it.name);
	}
}

/*
 * The archive's fd, through gzip or gunzip: the end of a pipe that tar
 * has in its place.
 */
static int
through(int fd, char *prog)
{
	char *argv[3], *path;
	int p[2], c;

	argv[0] = prog;
	argv[1] = mode == 'c' ? nil : "-g";	/* the archive may be on a disk, with whatever was there after it */
	argv[2] = nil;
	if((path = smprint("/bin/%s", prog)) == nil)
		fatal("out of memory");
	c = mode == 'c';
	if(pipe(p) < 0 || (filter = fork()) < 0){
		fprint(2, "tar: %r\n");
		exits("failed");
	}
	if(filter == 0){
		dup(c ? p[0] : fd, 0);
		dup(c ? fd : p[0], 1);
		close(p[0]);
		close(p[1]);
		if(fd > 2)
			close(fd);
		exec(path, argv);
		fprint(2, "tar: %s: %r\n", path);
		exits("exec");
	}
	close(p[0]);
	close(fd);
	return p[1];
}

static noreturn void
usage(void)
{
	fprint(2, "usage: tar c|t|x[vz][f archive] [names...]\n");
	exits("usage");
}

void
main(int argc, char *argv[])
{
	static uchar zero[2*Block];
	char *file;
	Waitmsg *w;
	int fd, i, zflag;

	if(argc < 2)
		usage();
	file = nil;
	zflag = 0;
	i = 2;
	for(char *k = argv[1]; *k != 0; k++)
		switch(*k){
		case 'c':
		case 't':
		case 'x':
			if(mode != 0)
				usage();
			mode = *k;
			break;
		case 'v':
			verbose = 1;
			break;
		case 'z':
			zflag = 1;
			break;
		case 'f':
			if(i >= argc)
				usage();
			file = argv[i++];
			break;
		case '-':
			if(k == argv[1])
				break;
			/* fall through */
		default:
			usage();
		}
	if(mode == 0)
		usage();
	if(mode == 'c' && i == argc){
		fprint(2, "tar: nothing to put in the archive\n");
		exits("usage");
	}
	fd = mode == 'c';
	if(file != nil){
		fd = mode == 'c' ? create(file, OWRITE, 0666) : open(file, OREAD);
		if(fd < 0){
			fprint(2, "tar: %s: %r\n", file);
			exits("archive");
		}
	}
	/* only what's a file with a length could be found again: standard output may be the console, or a pipe */
	haveself = mode == 'c' && file != nil && dirfstat(fd, &self) == 0;
	if(zflag)
		fd = through(fd, mode == 'c' ? "gzip" : "gunzip");
	if(mode == 'c'){
		Binit(&out, fd, OWRITE);
		for(; i < argc; i++)
			add(argv[i], nil);
		put(zero, sizeof zero);
		if(Bflush(&out) < 0){
			fprint(2, "tar: writing the archive: %r\n");
			exits("failed");
		}
	}else{
		Binit(&out, 1, OWRITE);
		in = fd;
		only = argv + i;
		nonly = argc - i;
		each();
		Bflush(&out);
		finishdirs();
		/* the rest of what gunzip has, so that it can end well */
		if(zflag)
			while(read(in, ibuf, sizeof ibuf) > 0)
				;
	}
	if(filter >= 0){
		close(fd);
		while((w = wait()) != nil && w->pid != filter)
			free(w);
		if(w != nil && w->msg[0] != 0)
			bad = 1;
	}
	exits(bad ? "errors" : nil);
}
