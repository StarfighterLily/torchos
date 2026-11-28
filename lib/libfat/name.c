/*
 * name.c: a FAT volume's directories (fat.h): reading their entries, long
 * names and short, finding a file, making, removing and renaming one.
 *
 * An entry is 32 bytes: the 8.3 name, the attributes, the times, the first
 * cluster and the size. A long name is in entries before its file's,
 * 13 UTF-16 units to each, the last piece first, with a checksum of the
 * 8.3 name that says whose they are. 0xE5 at the start of an entry says
 * it's free, and 0 that it and all after it are.
 */
#include <u.h>
#include <libc.h>
#include "fat.h"

enum {
	Nlong	= 20,		/* pieces in a long name */
	Nunit	= 13,		/* units in a piece */
	Efree	= 0xE5,
	Lowbase	= 0x08,		/* in byte 12 (Windows NT's): the 8.3 name is in small letters */
	Lowext	= 0x10,
};

/* where a piece's units are */
static uchar unitat[Nunit] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};

/* 8.3 names' bytes from 0x80: code page 437 */
static u16 cp437[128] = {
	0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
	0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
	0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
	0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
	0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
	0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
	0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
	0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

/* names */

/* a letter's capital, for the alphabets whose capitals are a fixed way off */
static Rune
fold(Rune r)
{
	if(r >= 'a' && r <= 'z')
		return r - 0x20;
	if((r >= 0xE0 && r <= 0xFE && r != 0xF7) || (r >= 0x3B1 && r <= 0x3C9 && r != 0x3C2) || (r >= 0x430 && r <= 0x44F))
		return r - 0x20;
	if(r >= 0x450 && r <= 0x45F)
		return r - 0x50;
	return r;
}

static int
same(char *a, char *b)
{
	Rune x, y;

	while(*a != 0 && *b != 0){
		a += chartorune(&x, a);
		b += chartorune(&y, b);
		if(fold(x) != fold(y))
			return 0;
	}
	return *a == *b;
}

static uchar
checksum(uchar *s)
{
	uchar sum;
	int i;

	sum = 0;
	for(i = 0; i < 11; i++)
		sum = ((sum&1)<<7 | sum>>1) + s[i];
	return sum;
}

/* the 8.3 name in an entry, in UTF-8; 0 if it's none */
static int
getshort(uchar *p, char *s)
{
	Rune r;
	char *s0, *dot;
	int i, c, end;

	s0 = s;
	dot = nil;
	for(i = 0; i < 11; i++){
		if(i == 8){
			dot = s;
			*s++ = '.';
		}
		/* spaces fill the base and the extension: one inside is part of the name */
		for(end = i < 8 ? 8 : 11; end > i && p[end-1] == ' '; end--)
			;
		if(end <= i)
			continue;
		c = p[i];
		if(i == 0 && c == 0x05)
			c = 0xE5;	/* as an entry's first byte, that would mean it's free */
		if(c < 0x20 || c == '/' || c == 0x7F)
			c = '_';
		if(c >= 0x80){
			r = cp437[c-0x80];
			s += runetochar(s, &r);
		}else{
			if(c >= 'A' && c <= 'Z' && (p[12] & (i < 8 ? Lowbase : Lowext)))
				c += 'a'-'A';
			*s++ = c;
		}
	}
	if(s == dot+1)
		s--;		/* no extension, no dot */
	*s = 0;
	return s0[0] != 0 && strcmp(s0, ".") != 0 && strcmp(s0, "..") != 0;
}

/* a long name's units as UTF-8: 0 if it can't be a name here */
static int
getlong(u16 *u, int n, char *s)
{
	Rune r;
	char *s0;
	int i;

	s0 = s;
	for(i = 0; i < n && u[i] != 0; i++){
		r = u[i];
		if(r >= 0xD800 && r <= 0xDFFF){
			if(r >= 0xDC00 || i+1 >= n || u[i+1] < 0xDC00 || u[i+1] > 0xDFFF)
				return 0;
			r = 0x10000 + ((r-0xD800)<<10) + (u[++i]-0xDC00);
		}
		if(r < 0x20 || r == '/' || r == 0x7F || s - s0 + runelen(r) > Fnamemax)
			return 0;
		s += runetochar(s, &r);
	}
	*s = 0;
	return s0[0] != 0 && strcmp(s0, ".") != 0 && strcmp(s0, "..") != 0;
}

/* may name be a new file's? Its units in u: how many, or -1 */
static int
units(char *name, u16 u[Nlong*Nunit])
{
	Rune r;
	int n, w;
	char *s;

	n = 0;
	for(s = name; *s != 0; s += w){
		w = chartorune(&r, s);
		if(r < 0x20 || r == 0x7F || (r == Runeerror && w == 1) || (r < 0x80 && strchr("\"*/:<>?\\|", r) != nil))
			goto bad;
		if(n+1 >= 255)
			goto bad;
		if(r >= 0x10000){
			u[n++] = 0xD800 + ((r-0x10000)>>10);
			u[n++] = 0xDC00 + ((r-0x10000)&0x3FF);
		}else
			u[n++] = r;
	}
	if(n == 0 || strlen(name) > Fnamemax || s[-1] == '.' || s[-1] == ' ')
		goto bad;
	return n;
bad:
	werrstr("bad file name");
	return -1;
}

static int
shortchar(int c)
{
	return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c < 0x80 && strchr("$%'-_@~`!(){}^#&", c) != nil);
}

/*
 * The 8.3 name a name is made into (fatgen103, "The Basis-Name Generation
 * Algorithm"): 1 if it's the name, all of it, capitals; 2 if it's that
 * but for small letters; 0 if it needs a number to be its own.
 */
static int
basis(char *name, uchar s[11])
{
	char *p, *dot;
	Rune r;
	int i, w, exact, lossy;

	memset(s, ' ', 11);
	exact = 1;
	lossy = 0;
	p = name;
	while(*p == '.' || *p == ' '){
		p++;
		lossy = 1;
	}
	if((dot = strrchr(p, '.')) == nil)
		dot = p + strlen(p);
	i = 0;
	for(; *p != 0; p += w){
		w = chartorune(&r, p);
		if(p == dot){
			i = 8;
			continue;
		}
		if(r == '.' || r == ' '){
			lossy = 1;
			continue;
		}
		if(r >= 'a' && r <= 'z'){
			r -= 'a'-'A';
			exact = 0;
		}
		if(r >= 0x80 || !shortchar(r)){
			r = '_';
			lossy = 1;
		}
		if(i == (p < dot ? 8 : 11)){
			lossy = 1;
			continue;
		}
		s[i++] = r;
	}
	if(s[0] == ' ')
		s[0] = '_';
	return lossy ? 0 : exact ? 1 : 2;
}

/* s with ~n at the end of its base */
static void
tail(uchar *s, int n)
{
	char t[16];
	int i, k;

	k = snprint(t, sizeof t, "~%d", n);
	for(i = 0; i < 8-k && s[i] != ' '; i++)
		;
	memmove(s+i, t, k);
}

/* directories */

/* where dir's idx'th entry is, counted in entries from the volume's start: 1, 0 if past dir's end, -1 */
static int
place(Fat *f, Fnode *dir, u32 idx, u64 *loc)
{
	u32 c, per, perclus;
	int r;

	per = f->secsize / Fentsz;
	if(idx >= Fdirmax)
		return 0;
	if(dir->isroot && f->type != 32){
		if(idx >= f->rootent)
			return 0;
		*loc = (u64)f->rootsec*per + idx;
		return 1;
	}
	perclus = f->cluslen / Fentsz;
	if(dir->clus == 0)
		return fatcorrupt(f, "a directory with no clusters");
	if((r = fatclus(f, dir, idx / perclus, &c)) != 1)
		return r;
	*loc = (u64)fatclussec(f, c)*per + idx%perclus;
	return 1;
}

/* an entry's bytes, in the cache */
static uchar*
at(Fat *f, u64 loc, Fblk **bp)
{
	Fblk *b;
	u32 per;

	per = f->secsize / Fentsz;
	if((b = fatblk(f, loc/per, 0)) == nil)
		return nil;
	if(bp != nil)
		*bp = b;
	return b->data + loc%per * Fentsz;
}

/* the file at or after *idx in dir, and *idx past it: 1, 0 at the end, -1 */
static int
next(Fat *f, Fnode *dir, u32 *idx, Fent *e)
{
	u16 u[Nlong*Nunit];
	uchar *p, sum;
	u64 loc;
	int i, r, want, nlong;

	want = -1;	/* the number of the next piece of a long name, 0 for the file it's of; -1 none */
	nlong = 0;
	sum = 0;
	for(;; ++*idx){
		if((r = place(f, dir, *idx, &loc)) != 1)
			return r;
		if((p = at(f, loc, nil)) == nil)
			return -1;
		if(p[0] == 0)
			return 0;
		if(p[0] == Efree){
			want = -1;
			continue;
		}
		if((p[11] & Alongmask) == Along){
			i = p[0] & 0x3F;
			if(p[0] & 0x40){
				want = i >= 1 && i <= Nlong ? i : -1;
				nlong = i;
				sum = p[13];
			}
			if(want <= 0 || i != want || p[13] != sum || p[12] != 0){
				want = -1;
				continue;
			}
			want--;
			for(i = 0; i < Nunit; i++)
				u[want*Nunit + i] = GET16(p+unitat[i]);
			continue;
		}
		if((p[11] & Avolume) || p[0] == '.' || !getshort(p, e->shortname)){
			want = -1;
			continue;
		}
		e->idx = *idx;
		e->loc = loc;
		e->attr = p[11];
		e->clus = GET16(p+26);
		if(f->type == 32)
			e->clus |= (u32)GET16(p+20) << 16;
		e->size = e->attr & Adir ? 0 : GET32(p+28);
		e->mtime = fatgettime(GET16(p+24), GET16(p+22));
		e->atime = fatgettime(GET16(p+18), 0);
		if(e->atime == 0)
			e->atime = e->mtime;
		e->nlong = 0;
		if(want == 0 && checksum(p) == sum){
			e->nlong = nlong;	/* its own, whether or not it's one to show */
			if(!getlong(u, nlong*Nunit, e->name))
				want = -1;
		}else
			want = -1;
		if(want != 0)
			strecpy(e->name, e->name + sizeof e->name, e->shortname);
		++*idx;
		return 1;
	}
}

static Fnode*
live(Fat *f, u64 loc)
{
	Fnode *n;

	for(n = f->hash[loc % Fnhash]; n != nil; n = n->next)
		if(n->loc == loc && !n->isroot)
			return n;
	return nil;
}

static void
qid(Fat *f, u64 loc, u64 *path, u32 *vers)
{
	Fgen *g;

	g = fatgen(f, loc, 0);
	*path = loc | (u64)(g != nil ? g->gen : 0) << 40;
	*vers = g != nil ? g->vers : 0;
}

/* the node of a file in dir: a new reference */
static Fnode*
getnode(Fat *f, Fnode *dir, Fent *e)
{
	Fnode *n, *p;

	if((n = live(f, e->loc)) != nil)
		return fatref(n);
	if(e->attr & Adir)
		for(p = dir; p != nil; p = p->parent)
			if(e->clus == p->clus || e->clus == 0){
				fatcorrupt(f, "a directory within itself");
				return nil;
			}
	if((n = mallocz(sizeof *n, 1)) == nil){
		werrstr("out of memory");
		return nil;
	}
	n->ref = 1;
	n->parent = fatref(dir);
	n->isdir = (e->attr & Adir) != 0;
	n->loc = e->loc;
	qid(f, n->loc, &n->path, &n->vers);
	n->idx = e->idx;
	n->nlong = e->nlong;
	n->attr = e->attr;
	n->clus = e->clus;
	n->size = e->size;
	n->mtime = e->mtime;
	n->atime = e->atime;
	strecpy(n->name, n->name + sizeof n->name, e->name);
	n->next = f->hash[n->loc % Fnhash];
	f->hash[n->loc % Fnhash] = n;
	return n;
}

int
fatdirread(Fat *f, Fnode *dir, u32 *idx, Fent *e, u64 *path, u32 *vers)
{
	Fnode *n;
	int r;

	if(dir->gone)
		return 0;
	if((r = next(f, dir, idx, e)) != 1)
		return r;
	qid(f, e->loc, path, vers);
	if((n = live(f, e->loc)) != nil){
		/* what it has that its entry hasn't yet */
		*path = n->path;
		*vers = n->vers;
		e->attr = n->attr;
		e->size = n->size;
		e->mtime = n->mtime;
		e->atime = n->atime;
	}
	return 1;
}

/* name's entry in dir: 1, 0 if there's none, -1 */
static int
find(Fat *f, Fnode *dir, char *name, Fent *e)
{
	u32 idx;
	int r;

	idx = 0;
	while((r = next(f, dir, &idx, e)) == 1)
		if(same(e->name, name) || same(e->shortname, name))
			return 1;
	return r;
}

Fnode*
fatwalk(Fat *f, Fnode *dir, char *name)
{
	Fent e;
	int r;

	if(!dir->isdir){
		werrstr("not a directory");
		return nil;
	}
	if(strcmp(name, "..") == 0 && !dir->gone)
		return fatref(dir->isroot ? dir : dir->parent);
	r = 0;
	if(!dir->gone)
		r = find(f, dir, name, &e);
	if(r == 1)
		return getnode(f, dir, &e);
	if(r == 0)
		werrstr("file does not exist");
	return nil;
}

/* is the 8.3 name s in dir, in an entry other than self's? 1, 0, -1 */
static int
shortused(Fat *f, Fnode *dir, uchar s[11], u64 self)
{
	uchar *p;
	u64 loc;
	u32 i;
	int r;

	for(i = 0; ; i++){
		if((r = place(f, dir, i, &loc)) != 1)
			return r;
		if((p = at(f, loc, nil)) == nil)
			return -1;
		if(p[0] == 0)
			return 0;
		if(p[0] != Efree && (p[11] & Alongmask) != Along && loc != self && memcmp(p, s, 11) == 0)
			return 1;
	}
}

/* an 8.3 name of its own in dir, for name: how many pieces of long name it needs too, or -1 */
static int
pickshort(Fat *f, Fnode *dir, char *name, u16 *u, int nu, u64 self, uchar s[11])
{
	uchar b[11];
	uint h;
	int i, kind, r, n;

	kind = basis(name, b);
	memmove(s, b, 11);
	if(kind != 0){
		if((r = shortused(f, dir, s, self)) <= 0)
			return r < 0 ? -1 : kind == 1 ? 0 : (nu + Nunit-1)/Nunit;
		/* a file of that 8.3 name that isn't found by it: in another case, letters of code page 437 */
	}
	for(n = 1; n < 5; n++){
		memmove(s, b, 11);
		tail(s, n);
		if((r = shortused(f, dir, s, self)) <= 0)
			return r < 0 ? -1 : (nu + Nunit-1)/Nunit;
	}
	/* many alike: two letters and four digits from the whole name, as Windows does */
	h = 0;
	for(i = 0; i < nu; i++)
		h = h*37 + u[i];
	for(n = 0; n < 0x10000; n++){
		memmove(s, b, 11);
		for(i = 0; i < 2 && s[i] != ' '; i++)
			;
		memset(s+i, ' ', 8-i);
		for(r = 12; r >= 0; r -= 4)
			s[i++] = "0123456789ABCDEF"[(h + n)>>r & 15];
		tail(s, 1);
		if((r = shortused(f, dir, s, self)) <= 0)
			return r < 0 ? -1 : (nu + Nunit-1)/Nunit;
	}
	werrstr("directory full");
	return -1;
}

/*
 * Room in dir for need entries together: the first one's index, or -1.
 * Entries after one that says the rest are free may hold anything, so
 * the one after the room, if it's the first such, is made to say so too.
 */
static int
room(Fat *f, Fnode *dir, int need, u32 *idx)
{
	Fblk *b;
	uchar *p;
	u64 loc;
	u32 i;
	int r, run, end;

	run = 0;
	end = 0;
	for(i = 0; run < need; i++){
		if((r = place(f, dir, i, &loc)) < 0)
			return -1;
		if(r == 0){
			if(i >= Fdirmax || (dir->isroot && f->type != 32)){
				werrstr("directory full");
				return -1;
			}
			if(fatgrowdir(f, dir) < 0)
				return -1;
			/* zeros: the rest are free, as they were if the end was marked */
			if((r = place(f, dir, i, &loc)) != 1)
				return r < 0 ? -1 : fatcorrupt(f, "a directory that did not grow");
		}
		if((p = at(f, loc, nil)) == nil)
			return -1;
		if(p[0] == 0)
			end = 1;
		if(end || p[0] == Efree)
			run++;
		else
			run = 0;
	}
	*idx = i - need;
	if(end){
		if((r = place(f, dir, i, &loc)) < 0)
			return -1;
		if(r == 1){
			if((p = at(f, loc, &b)) == nil)
				return -1;
			if(p[0] != 0){
				p[0] = 0;
				b->dirty = 1;
			}
		}
	}
	return 0;
}

/* an entry, its long name before it, into dir from idx: the short one's place */
static int
putentries(Fat *f, Fnode *dir, u32 idx, uchar ent[Fentsz], u16 *u, int nu, int nlong, u64 *loc)
{
	Fblk *b;
	uchar *p, sum;
	int i, j, k, v;

	sum = checksum(ent);
	for(i = nlong; i >= 0; i--, idx++){
		if(place(f, dir, idx, loc) != 1 || (p = at(f, *loc, &b)) == nil){
			f->bad = 1;	/* room said it was there, and some may be written */
			return -1;
		}
		if(i == 0)
			memmove(p, ent, Fentsz);
		else{
			memset(p, 0, Fentsz);
			p[0] = i == nlong ? i | 0x40 : i;
			p[11] = Along;
			p[13] = sum;
			for(j = 0; j < Nunit; j++){
				k = (i-1)*Nunit + j;
				v = k < nu ? u[k] : k == nu ? 0 : 0xFFFF;
				PUT16(p+unitat[j], v);
			}
		}
		b->dirty = 1;
	}
	return 0;
}

/* the entry at idx in dir, and the nlong before it, made free */
static int
freeentries(Fat *f, Fnode *dir, u32 idx, int nlong)
{
	Fblk *b;
	uchar *p;
	u64 loc;
	u32 i;

	for(i = idx - nlong; i <= idx; i++){
		if(place(f, dir, i, &loc) != 1 || (p = at(f, loc, &b)) == nil){
			f->bad = 1;
			return -1;
		}
		p[0] = Efree;
		b->dirty = 1;
	}
	return 0;
}

static void
dirtouched(Fat *f, Fnode *dir)
{
	Fgen *g;

	dir->vers++;
	if(!dir->isroot){
		dir->mtime = f->now();
		dir->dirty = 1;
		if((g = fatgen(f, dir->loc, 1)) != nil)
			g->vers = dir->vers;
	}
}

Fnode*
fatcreate(Fat *f, Fnode *dir, char *name, int isdir, int rdonly)
{
	u16 u[Nlong*Nunit];
	uchar ent[Fentsz], *p;
	Fblk *b;
	Fent e;
	Fgen *g;
	Fnode *n;
	u32 idx, c, t;
	u64 loc;
	int r, nu, nlong;

	if(!dir->isdir || dir->gone){
		werrstr(dir->isdir ? "file does not exist" : "not a directory");
		return nil;
	}
	if(strcmp(name, ".") == 0 || strcmp(name, "..") == 0){
		werrstr("bad file name");
		return nil;
	}
	if((nu = units(name, u)) < 0)
		return nil;
	if((r = find(f, dir, name, &e)) != 0){
		if(r > 0)
			werrstr("file already exists");
		return nil;
	}
	if(fatbegin(f) < 0)
		return nil;
	memset(ent, 0, sizeof ent);
	if((nlong = pickshort(f, dir, name, u, nu, 0, ent)) < 0)
		return nil;
	if(room(f, dir, nlong+1, &idx) < 0)
		return nil;
	t = f->now();
	ent[11] = isdir ? Adir : rdonly ? Aarchive|Ardonly : Aarchive;
	fatputtime(ent+16, ent+14, t);
	fatputtime(ent+18, nil, t);
	fatputtime(ent+24, ent+22, t);
	c = 0;
	if(isdir){
		/* its cluster is a whole directory before anything says where it is */
		if((c = fatalloc(f, 0)) == 0)
			return nil;
		if(fatzeroclus(f, c) < 0)
			return nil;
		if((p = at(f, (u64)fatclussec(f, c) * (f->secsize/Fentsz), &b)) == nil){
			fatfreechain(f, c, 1);
			return nil;
		}
		memmove(p, ent, Fentsz);
		memset(p, ' ', 11);
		p[0] = '.';
		PUT16(p+26, c);
		if(f->type == 32)
			PUT16(p+20, c>>16);
		memmove(p+Fentsz, ent, Fentsz);
		p += Fentsz;
		memset(p, ' ', 11);
		p[0] = p[1] = '.';
		if(!dir->isroot){	/* the root is 0 there, even FAT32's */
			PUT16(p+26, dir->clus);
			if(f->type == 32)
				PUT16(p+20, dir->clus>>16);
		}
		b->dirty = 1;
		if(fatwriteblks(f, 1) < 0 || fatwriteblks(f, 0) < 0)
			return nil;
		PUT16(ent+26, c);
		if(f->type == 32)
			PUT16(ent+20, c>>16);
	}
	if(putentries(f, dir, idx, ent, u, nu, nlong, &loc) < 0)
		return nil;
	if((g = fatgen(f, loc, 1)) != nil)
		g->vers++;
	dirtouched(f, dir);
	memset(&e, 0, sizeof e);
	e.idx = idx + nlong;
	e.nlong = nlong;
	e.loc = loc;
	e.attr = ent[11];
	e.clus = c;
	e.mtime = e.atime = t;
	strecpy(e.name, e.name + sizeof e.name, name);
	if((n = getnode(f, dir, &e)) == nil)
		return nil;
	if(fatsync(f) < 0){
		fatput(f, n);
		return nil;
	}
	return n;
}

int
fatremove(Fat *f, Fnode *n)
{
	Fnode **l;
	Fgen *g;
	Fent e;
	u32 idx;
	int r;

	if(n->isroot){
		werrstr("permission denied");
		return -1;
	}
	if(n->gone){
		werrstr("file does not exist");
		return -1;
	}
	if(n->isdir){
		idx = 0;
		if((r = next(f, n, &idx, &e)) != 0){
			if(r > 0)
				werrstr("directory not empty");
			return -1;
		}
	}
	if((g = fatgen(f, n->loc, 1)) == nil)
		return -1;
	if(fatbegin(f) < 0)
		return -1;
	if(freeentries(f, n->parent, n->idx, n->nlong) < 0)
		return -1;
	if(fatwriteblks(f, 1) < 0 || fatwriteblks(f, 0) < 0)
		return -1;
	g->gen++;
	dirtouched(f, n->parent);
	for(l = &f->hash[n->loc % Fnhash]; *l != n; l = &(*l)->next)
		;
	*l = n->next;
	n->gone = 1;
	n->dirty = 0;
	f->ngone++;
	return 0;	/* its clusters go, and the rest is written, with the last reference */
}

int
fatrename(Fat *f, Fnode *n, char *name)
{
	u16 u[Nlong*Nunit];
	uchar ent[Fentsz], *p;
	Fnode *dir, **l;
	Fent e;
	Fgen *g, *og;
	u64 loc;
	u32 idx;
	int r, nu, nlong;

	dir = n->parent;
	if(n->isroot){
		werrstr("permission denied");
		return -1;
	}
	if(n->gone){
		werrstr("file does not exist");
		return -1;
	}
	if(strcmp(name, n->name) == 0)
		return 0;
	if(strcmp(name, ".") == 0 || strcmp(name, "..") == 0){
		werrstr("bad file name");
		return -1;
	}
	if((nu = units(name, u)) < 0)
		return -1;
	/* only itself may have the name: in other letters' case, or as its 8.3 name */
	if((r = find(f, dir, name, &e)) < 0)
		return -1;
	if(r == 1 && e.loc != n->loc){
		werrstr("file already exists");
		return -1;
	}
	if((og = fatgen(f, n->loc, 1)) == nil)
		return -1;
	if(fatbegin(f) < 0)
		return -1;
	if(n->dirty && (fatlink(f) < 0 || fatput1(f, n) < 0))
		return -1;
	if((p = at(f, n->loc, nil)) == nil)
		return -1;
	memmove(ent, p, Fentsz);
	ent[12] = 0;		/* no small letters in its 8.3 name */
	if((nlong = pickshort(f, dir, name, u, nu, n->loc, ent)) < 0)
		return -1;
	if(room(f, dir, nlong+1, &idx) < 0)
		return -1;
	if(putentries(f, dir, idx, ent, u, nu, nlong, &loc) < 0)
		return -1;
	if(fatwriteblks(f, 1) < 0 || fatwriteblks(f, 0) < 0)
		return -1;
	if(freeentries(f, dir, n->idx, n->nlong) < 0)
		return -1;
	og->gen++;
	for(l = &f->hash[n->loc % Fnhash]; *l != n; l = &(*l)->next)
		;
	*l = n->next;
	n->loc = loc;
	n->idx = idx + nlong;
	n->nlong = nlong;
	n->next = f->hash[loc % Fnhash];
	f->hash[loc % Fnhash] = n;
	strecpy(n->name, n->name + sizeof n->name, name);
	if((g = fatgen(f, loc, 1)) != nil)
		g->vers = n->vers;
	dirtouched(f, dir);
	return fatsync(f);
}
