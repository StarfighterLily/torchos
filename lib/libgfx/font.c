#include <u.h>
#include <libc.h>
#include "gfx.h"

/*
 * Fonts (font(6)): Plan 9's. A font file says the height and the ascent,
 * then on each line a first and last rune (and, if it isn't 0, the first
 * character's place) and the file their subfont is in, beside it. A
 * subfont is an image one bit deep, all the characters side by side, then
 * its number of characters, height and ascent, and six bytes for each
 * character (and one more, for where the last ends): where its ink begins
 * in the image, the rows it has ink in, its left bearing, and how far to
 * move after it.
 *
 * A rune is looked for in each line that holds it, in order, so the lines
 * after a font's own can be another's, for what it lacks. Glyphs are read
 * a page of 256 runes at a time, the first time one of them is wanted: a
 * fallback may have tens of thousands, and few programs draw many.
 */

enum {
	Runepages = (Runemax + 1) >> 8,
	Maxfile	= 1<<20,
	Maxheight = 256,
	Maxchars = 65536,
	Maxranges = 1024,
	Hdrsize	= 60,		/* an image's: five numbers, twelve bytes each */
	Maxname	= 256,
};

struct Range {
	Rune	lo, hi;
	int	first;		/* lo's place in the subfont */
	char	*file;
};

static uchar*
readfile(char *name, long *np)
{
	uchar *buf;
	long n, k;
	int fd;

	if((fd = open(name, OREAD)) < 0)
		return nil;
	if((buf = malloc(Maxfile + 1)) == nil){
		close(fd);
		return nil;
	}
	k = 0;
	for(n = 0; n < Maxfile; n += k)
		if((k = read(fd, buf + n, Maxfile - n)) <= 0)
			break;
	close(fd);
	if(k < 0){
		free(buf);
		return nil;
	}
	buf[n] = 0;
	*np = n;
	return buf;
}

/* a number from a field of twelve bytes */
static int
field(uchar *p)
{
	char s[13];

	memmove(s, p, 12);
	s[12] = 0;
	return atoi(s);
}

/*
 * A glyph from a subfont's image: its ink cut out, at a scale of 1 or 2,
 * dy rows further down than it is there. c is its six bytes.
 */
static int
addglyph(Font *f, Glyph *g, uchar *img, int rows, int height, int width, uchar *c, int scale, int dy)
{
	uchar *row, *bits;
	int rb, x, w, v;

	x = c[0] | c[1] << 8;
	w = (c[6] | c[7] << 8) - x;
	if(w < 0 || x + w > width)
		return 0;		/* it makes no sense: it's not in the font */
	rb = (w * scale + 7) / 8;
	if((bits = mallocz(f->height * rb + 1, 1)) == nil)
		return -1;
	for(int y = 0; y < f->height; y++){
		v = (y - dy) / scale;
		if(y < dy || v >= height)
			continue;
		row = img + (usize)v * rows;
		for(int i = 0; i < w * scale; i++)
			if(row[(x + i/scale) / 8] & (0x80 >> (x + i/scale) % 8))
				bits[y*rb + i/8] |= 0x80 >> i%8;
	}
	g->bits = bits;
	g->bw = w * scale;
	g->left = (s8)c[4] * scale;
	g->w = c[5] * scale;
	return 0;
}

/* the runes of page pg that r has and the font hasn't yet */
static int
subfont(Font *f, Range *r, Glyph *pg, Rune page)
{
	uchar *buf, *img, *c;
	int w, h, rows, nchar, ascent, ch, scale, dy, rv;
	long n;

	if((buf = readfile(r->file, &n)) == nil)
		return -1;
	rv = -1;
	if(n < Hdrsize || memcmp(buf, "         k1 ", 12) != 0)
		goto out;
	w = field(buf + 36) - field(buf + 12);
	h = field(buf + 48) - field(buf + 24);
	if(w < 0 || h <= 0 || h > Maxheight || w > Maxfile)
		goto out;
	rows = (w + 7) / 8;
	if(n < Hdrsize + (long)rows * h + 36)
		goto out;
	img = buf + Hdrsize;
	c = img + (usize)rows * h;
	nchar = field(c);
	ascent = field(c + 24);
	c += 36;
	if(nchar <= 0 || nchar > Maxchars || ascent < 0 || ascent > h || buf + n - c < 6 * ((long)nchar + 1))
		goto out;
	/* one just as high as the font goes where it is, one half as high twice as large, and others by the base line */
	scale = h * 2 == f->height ? 2 : 1;
	dy = h * scale == f->height ? 0 : f->ascent - ascent;
	rv = 0;
	for(Rune k = page << 8; k <= (page << 8 | 0xff); k++){
		if(k < r->lo || k > r->hi || pg[k & 0xff].w != 0)
			continue;
		ch = r->first + (int)(k - r->lo);
		if(ch < 0 || ch >= nchar || c[6*ch + 5] == 0)
			continue;		/* not in this one */
		if(addglyph(f, &pg[k & 0xff], img, rows, h, w, c + 6*ch, scale, dy) < 0)
			break;			/* no memory: those that could be had */
	}
out:
	if(rv < 0)
		werrstr("%s: not a subfont", r->file);
	free(buf);
	return rv;
}

/* a page's glyphs, read: -1 if one of the files it should be in can't be, or isn't what it should be */
static int
loadpage(Font *f, Rune page)
{
	Glyph *pg;
	int rv;

	if((pg = mallocz(256 * sizeof(Glyph), 1)) == nil)
		return -1;
	f->page[page] = pg;
	rv = 0;
	for(int i = 0; i < f->nrange; i++)
		if(f->range[i].lo <= (page << 8 | 0xff) && f->range[i].hi >= page << 8)
			if(subfont(f, &f->range[i], pg, page) < 0)
				rv = -1;
	return rv;
}

Glyph*
fontglyph(Font *f, Rune r)
{
	Glyph *pg;

	if(r > Runemax)
		return &f->missing;
	if(f->page[r >> 8] == nil)
		loadpage(f, r >> 8);
	pg = f->page[r >> 8];
	if(pg != nil && pg[r & 0xff].w != 0)
		return &pg[r & 0xff];
	return &f->missing;
}

/* the box for a rune the font hasn't got: as wide as a letter */
static int
makebox(Font *f)
{
	Glyph *n;
	int rb, w;

	n = fontglyph(f, 'n');
	w = n->w > 2 ? n->w : f->height / 2;
	rb = (w + 7) / 8;
	if((f->missing.bits = mallocz(f->height * rb, 1)) == nil)
		return -1;
	f->missing.w = f->missing.bw = w;
	for(int y = 2; y < f->height - 2; y++)
		for(int x = 1; x < w - 1; x++)
			if(y == 2 || y == f->height - 3 || x == 1 || x == w - 2)
				f->missing.bits[y*rb + x/8] |= 0x80 >> x%8;
	return 0;
}

void
fontfree(Font *f)
{
	if(f == nil)
		return;
	if(f->page != nil)
		for(int i = 0; i < Runepages; i++)
			if(f->page[i] != nil){
				for(int j = 0; j < 256; j++)
					free(f->page[i][j].bits);
				free(f->page[i]);
			}
	for(int i = 0; i < f->nrange; i++)
		free(f->range[i].file);
	free(f->range);
	free(f->page);
	free(f->missing.bits);
	free(f);
}

/* a line: lo hi [first] file; the file beside the font's unless it begins with / */
static int
addrange(Font *f, char *line, char *dir, int ndir)
{
	char *w[5];
	vlong lo, hi;
	Range *r;
	int nw;

	nw = tokenize(line, w, nelem(w));
	if(nw == 0)
		return 0;
	if(nw != 3 && nw != 4)
		return -1;
	lo = strtol(w[0], nil, 0);
	hi = strtol(w[1], nil, 0);
	if(lo < 0 || hi < lo || hi > Runemax || f->nrange == Maxranges)
		return -1;
	r = &f->range[f->nrange];
	r->lo = lo;
	r->hi = hi;
	r->first = nw == 4 ? atoi(w[2]) : 0;
	r->file = w[nw-1][0] == '/' ? strdup(w[nw-1]) : smprint("%.*s%s", ndir, dir, w[nw-1]);
	if(r->file == nil)
		return -1;
	f->nrange++;
	return 0;
}

Font*
fontopen(char *file)
{
	char **lines, *w[3], *slash;
	uchar *buf;
	Font *f;
	long n;
	int nl, rv;

	if(file == nil)
		file = "/lib/font/spleen/8x16.font";
	if((buf = readfile(file, &n)) == nil)
		return nil;
	lines = malloc((Maxranges + 2) * sizeof lines[0]);
	f = mallocz(sizeof *f, 1);
	if(lines == nil || f == nil || (f->page = mallocz(Runepages * sizeof f->page[0], 1)) == nil
	|| (f->range = mallocz(Maxranges * sizeof f->range[0], 1)) == nil)
		goto fail;
	nl = getfields((char*)buf, lines, Maxranges + 2, 1, "\n");
	if(nl < 1 || tokenize(lines[0], w, nelem(w)) < 2)
		goto bad;
	f->height = atoi(w[0]);
	f->ascent = atoi(w[1]);
	if(f->height <= 0 || f->height > Maxheight || f->ascent < 0 || f->ascent > f->height)
		goto bad;
	slash = strrchr(file, '/');
	for(int i = 1; i < nl; i++)
		if(addrange(f, lines[i], file, slash != nil ? slash + 1 - file : 0) < 0)
			goto bad;
	/* the first page now: a font without its letters isn't one, though it may be without what it falls back on */
	rv = loadpage(f, 0);
	for(Rune r = ' '; r < 0x7f; r++)
		if(f->page[0][r].w > f->width)
			f->width = f->page[0][r].w;
	if(f->width == 0 && rv < 0)
		goto fail;
	if(f->width == 0)
		goto bad;
	if(makebox(f) < 0)
		goto fail;
	free(lines);
	free(buf);
	return f;
bad:
	werrstr("%s: not a font", file);
fail:
	free(lines);
	free(buf);
	fontfree(f);
	return nil;
}

int
fontwidth(Font *f, char *s, int n)
{
	char *e;
	Rune r;
	int w;

	e = n < 0 ? s + strlen(s) : s + n;
	for(w = 0; s < e; w += fontglyph(f, r)->w)
		s += chartorune(&r, s);
	return w;
}

static void
drawglyph(Image *m, int x, int y, Glyph *g, int height, u32 c)
{
	Rect r;
	uchar *row;
	u32 *p;
	int rb;

	x += g->left;
	r = rectisect(rectisect(rectat(x, y, g->bw, height), imgrect(m)), m->clip);
	rb = (g->bw + 7) / 8;
	for(int j = r.y0; j < r.y1; j++){
		row = g->bits + (j - y) * rb;
		p = m->pix + (vlong)j * m->stride;
		for(int i = r.x0; i < r.x1; i++)
			if(row[(i - x) / 8] & (0x80 >> (i - x) % 8))
				p[i] = c;
	}
}

int
imgtext(Image *m, int x, int y, Font *f, u32 c, char *s, int n)
{
	char *e;
	Glyph *g;
	Rune r;

	e = n < 0 ? s + strlen(s) : s + n;
	while(s < e){
		s += chartorune(&r, s);
		g = fontglyph(f, r);
		drawglyph(m, x, y, g, f->height, c);
		x += g->w;
	}
	return x;
}

void
imgcell(Image *m, int x, int y, Font *f, Rune rune, u32 fg, u32 bg)
{
	Glyph *g;
	u32 *p;
	int bits;

	if(rune == ' ' || rune == 0){
		imgfill(m, rectat(x, y, f->width, f->height), bg);
		return;
	}
	g = fontglyph(f, rune);
	if(g->w != 8 || g->bw != 8 || g->left != 0 || f->width != 8
	|| x < m->clip.x0 || y < m->clip.y0 || x + 8 > m->clip.x1 || y + f->height > m->clip.y1
	|| x < 0 || y < 0 || x + 8 > m->w || y + f->height > m->h){
		imgfill(m, rectat(x, y, g->w > f->width ? g->w : f->width, f->height), bg);
		drawglyph(m, x, y, g, f->height, fg);
		return;
	}
	/* a whole cell eight wide, as nearly all are */
	for(int j = 0; j < f->height; j++){
		p = m->pix + (vlong)(y + j) * m->stride + x;
		bits = g->bits[j];
		for(int i = 0; i < 8; i++)
			p[i] = bits & (0x80 >> i) ? fg : bg;
	}
}
