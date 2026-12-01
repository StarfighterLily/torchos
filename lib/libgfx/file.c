#include <u.h>
#include <libc.h>
#include "gfx.h"
#include "gfximpl.h"

/*
 * Images in files: PNG (png.c), and Plan 9's image(6) as it is when not
 * compressed: five fields of twelve bytes (the pixels' format and the
 * rectangle), then the rows.
 */

enum {
	Maxfile	= 128<<20,
	Hdrsize	= 60,
};

/* all of it, however long; nil if it can't be had */
static uchar*
readall(int fd, long *np)
{
	uchar *buf, *t;
	long n, size, k;

	size = 64*1024;
	if((buf = malloc(size)) == nil)
		return nil;
	for(n = 0;; n += k){
		if(n == size){
			size *= 2;
			if(size > Maxfile || (t = realloc(buf, size)) == nil){
				werrstr("image file too big");
				free(buf);
				return nil;
			}
			buf = t;
		}
		if((k = read(fd, buf + n, size - n)) <= 0)
			break;
	}
	if(k < 0){
		free(buf);
		return nil;
	}
	*np = n;
	return buf;
}

static int
wrfd(void *v, void *buf, int n)
{
	return write(*(int*)v, buf, n) == n ? n : -1;
}

Image*
pngread(int fd)
{
	uchar *buf;
	Image *m;
	long n;

	if((buf = readall(fd, &n)) == nil)
		return nil;
	m = pngdecode(buf, n);
	free(buf);
	return m;
}

int
pngwrite(int fd, Image *m)
{
	return pngencode(m, wrfd, &fd);
}

/* the formats read: how many bytes, and where in them each colour is (-1: not there) */
static struct {
	char	*name;
	int	n;
	int	r, g, b, a;
} formats[] = {
	{"x8r8g8b8",	4,	2, 1, 0, -1},
	{"a8r8g8b8",	4,	2, 1, 0, 3},
	{"r8g8b8",	3,	2, 1, 0, -1},
	{"r8g8b8a8",	4,	3, 2, 1, 0},
	{"x8b8g8r8",	4,	0, 1, 2, -1},
	{"k8",		1,	0, 0, 0, -1},
};

static Image*
p9decode(uchar *buf, long n)
{
	char s[Hdrsize+1], *f[6];
	Image *m;
	uchar *p;
	int w, h, i;
	u32 a;

	if(n < Hdrsize)
		goto bad;
	memmove(s, buf, Hdrsize);
	s[Hdrsize] = 0;
	if(tokenize(s, f, nelem(f)) != 5)
		goto bad;
	for(i = 0; i < (int)nelem(formats); i++)
		if(strcmp(formats[i].name, f[0]) == 0)
			break;
	w = atoi(f[3]) - atoi(f[1]);
	h = atoi(f[4]) - atoi(f[2]);
	if(i == (int)nelem(formats) || w <= 0 || h <= 0 || w > Imgmax || h > Imgmax || n - Hdrsize < (long)w * h * formats[i].n)
		goto bad;
	if((m = imgalloc(w, h)) == nil)
		return nil;
	p = buf + Hdrsize;
	for(long k = 0; k < (long)w * h; k++, p += formats[i].n){
		a = formats[i].a < 0 ? 0xff : p[formats[i].a];
		if(a != 0xff)
			m->alpha = 1;
		m->pix[k] = a << 24 | (u32)p[formats[i].r] << 16 | p[formats[i].g] << 8 | p[formats[i].b];
	}
	return m;
bad:
	werrstr("not an image");
	return nil;
}

Image*
imgread(int fd)
{
	uchar *buf;
	Image *m;
	long n;

	if((buf = readall(fd, &n)) == nil)
		return nil;
	m = n > 0 && buf[0] == 0x89 ? pngdecode(buf, n) : p9decode(buf, n);
	free(buf);
	return m;
}

int
imgwrite(int fd, Image *m)
{
	char h[Hdrsize+1];
	u32 *row;

	snprint(h, sizeof h, "%11s %11d %11d %11d %11d ", m->alpha ? "a8r8g8b8" : "x8r8g8b8", 0, 0, m->w, m->h);
	if(write(fd, h, Hdrsize) != Hdrsize)
		return -1;
	for(int y = 0; y < m->h; y++){
		row = m->pix + (vlong)y * m->stride;	/* little-endian, as the file is */
		if(write(fd, row, m->w * 4) != m->w * 4)
			return -1;
	}
	return 0;
}
