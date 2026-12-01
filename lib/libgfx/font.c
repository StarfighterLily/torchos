#include <u.h>
#include <libc.h>
#include "gfx.h"

/*
 * Fonts (font(6)): Plan 9's. A font file says the height and the ascent,
 * then on each line a first and last rune (and, if it isn't 0, the first
 * character's place) and the file their subfont is in, beside it. A
 * subfont is an image one bit deep, all the characters side by side, then
 * its number of characters, height and ascent, and six bytes for each
 * character (and one more, for where the last ends): where it begins
 * in the image, the rows it has ink in, its left bearing, and how far to
 * move after it. As Torch reads it a glyph is as wide as it moves.
 */

enum {
	Runepages = (Runemax + 1) >> 8,
	Maxfile	= 1<<20,
	Maxheight = 256,
	Maxchars = 65536,
	Hdrsize	= 60,		/* an image's: five numbers, twelve bytes each */
	Maxname	= 256,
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

Glyph*
fontglyph(Font *f, Rune r)
{
	Glyph *pg;

	if(r <= Runemax && (pg = f->page[r >> 8]) != nil && pg[r & 0xff].bits != nil)
		return &pg[r & 0xff];
	return &f->missing;
}

/* glyph c of a subfont, as rune r: its bits cut from the image, rows bytes a row */
static int
addglyph(Font *f, Rune r, uchar *img, int rows, int height, int x, int width)
{
	Glyph *g;
	uchar *row;
	int rb;

	if(f->page[r >> 8] == nil && (f->page[r >> 8] = mallocz(256 * sizeof(Glyph), 1)) == nil)
		return -1;
	g = &f->page[r >> 8][r & 0xff];
	rb = (width + 7) / 8;
	free(g->bits);
	if((g->bits = mallocz(f->height * rb, 1)) == nil)
		return -1;
	g->w = width;
	for(int y = 0; y < height && y < f->height; y++){
		row = img + (usize)y * rows;
		for(int i = 0; i < width && x + i < rows*8; i++)
			if(row[(x + i) / 8] & (0x80 >> (x + i) % 8))
				g->bits[y*rb + i/8] |= 0x80 >> i%8;
	}
	if(width > f->width)
		f->width = width;
	return 0;
}

/* the subfont in file, as the runes from lo to hi, the first of them its character first */
static int
subfont(Font *f, char *file, Rune lo, Rune hi, int first)
{
	uchar *buf, *img, *c;
	long n;
	int w, h, rows, nchar, x, r, ch;

	if((buf = readfile(file, &n)) == nil)
		return -1;
	r = -1;
	if(n < Hdrsize || memcmp(buf, "         k1 ", 12) != 0)
		goto bad;
	w = field(buf + 36) - field(buf + 12);
	h = field(buf + 48) - field(buf + 24);
	rows = (w + 7) / 8;
	if(w <= 0 || h <= 0 || h > Maxheight || w > Maxfile || n < Hdrsize + (long)rows * h + 36)
		goto bad;
	img = buf + Hdrsize;
	c = img + (usize)rows * h;
	nchar = field(c);
	c += 36;
	if(nchar <= 0 || nchar > Maxchars || buf + n - c < 6 * ((long)nchar + 1))
		goto bad;
	for(Rune k = lo; k <= hi; k++){
		ch = first + (int)(k - lo);
		if(ch >= nchar)
			break;
		x = c[6*ch] | c[6*ch + 1] << 8;
		if(c[6*ch + 5] == 0)
			continue;		/* not in the font */
		if(addglyph(f, k, img, rows, h, x, c[6*ch + 5]) < 0){
			free(buf);
			return -1;
		}
	}
	r = 0;
bad:
	if(r < 0)
		werrstr("%s: not a subfont", file);
	free(buf);
	return r;
}

/* the box for a rune the font hasn't got: as wide as a letter */
static int
makebox(Font *f)
{
	Glyph *n;
	int rb, w;

	n = fontglyph(f, 'n');
	w = n->w > 0 ? n->w : f->height / 2;
	rb = (w + 7) / 8;
	if((f->missing.bits = mallocz(f->height * rb, 1)) == nil)
		return -1;
	f->missing.w = w;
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
	free(f->page);
	free(f->missing.bits);
	free(f);
}

Font*
fontopen(char *file)
{
	char *lines[512], *w[5], path[Maxname], *dir;
	uchar *buf;
	Font *f;
	long n;
	int nl, nw;
	vlong lo, hi;

	if(file == nil)
		file = "/lib/font/spleen/8x16.font";
	if((buf = readfile(file, &n)) == nil)
		return nil;
	f = mallocz(sizeof *f, 1);
	if(f == nil || (f->page = mallocz(Runepages * sizeof f->page[0], 1)) == nil)
		goto fail;
	nl = getfields((char*)buf, lines, nelem(lines), 1, "\n");
	if(nl < 1 || tokenize(lines[0], w, nelem(w)) < 2)
		goto bad;
	f->height = atoi(w[0]);
	f->ascent = atoi(w[1]);
	if(f->height <= 0 || f->height > Maxheight || f->ascent < 0 || f->ascent > f->height)
		goto bad;
	snprint(path, sizeof path, "%s", file);
	if((dir = strrchr(path, '/')) != nil)
		dir++;
	else
		dir = path;
	for(int i = 1; i < nl; i++){
		nw = tokenize(lines[i], w, nelem(w));
		if(nw == 0)
			continue;
		if(nw != 3 && nw != 4)
			goto bad;
		lo = strtol(w[0], nil, 0);
		hi = strtol(w[1], nil, 0);
		if(lo < 0 || hi < lo || hi > Runemax)
			goto bad;
		if(w[nw-1][0] == '/')
			snprint(path, sizeof path, "%s", w[nw-1]);
		else
			snprint(dir, path + sizeof path - dir, "%s", w[nw-1]);
		if(subfont(f, path, lo, hi, nw == 4 ? atoi(w[2]) : 0) < 0)
			goto fail;
		if(w[nw-1][0] == '/'){
			snprint(path, sizeof path, "%s", file);
			dir = strrchr(path, '/') != nil ? strrchr(path, '/') + 1 : path;
		}
	}
	if(f->width == 0)
		goto bad;
	if(makebox(f) < 0)
		goto fail;
	free(buf);
	return f;
bad:
	werrstr("%s: not a font", file);
fail:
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

	r = rectisect(rectisect(rectat(x, y, g->w, height), imgrect(m)), m->clip);
	rb = (g->w + 7) / 8;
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
	uchar *row;
	u32 *p;
	int rb, bits;

	if(rune == ' ' || rune == 0){
		imgfill(m, rectat(x, y, f->width, f->height), bg);
		return;
	}
	g = fontglyph(f, rune);
	if(g->w != 8 || f->width != 8 || x < m->clip.x0 || y < m->clip.y0 || x + 8 > m->clip.x1 || y + f->height > m->clip.y1
	|| x < 0 || y < 0 || x + 8 > m->w || y + f->height > m->h){
		imgfill(m, rectat(x, y, f->width, f->height), bg);
		drawglyph(m, x, y, g, f->height, fg);
		return;
	}
	/* a whole cell eight wide, as nearly all are */
	rb = 1;
	for(int j = 0; j < f->height; j++){
		row = g->bits + j * rb;
		p = m->pix + (vlong)(y + j) * m->stride + x;
		bits = *row;
		for(int i = 0; i < 8; i++)
			p[i] = bits & (0x80 >> i) ? fg : bg;
	}
}
