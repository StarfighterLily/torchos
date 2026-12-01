/*
 * fonttest.c: libgfx's fonts on the host, for tools/hosttest.py.
 *
 *	fonttest dir seed rounds
 *
 * dir is /lib/font as the build made it. Each font is opened and every
 * rune's glyph looked at and drawn; then, for the rounds, with the files damaged as they're read
 * (bytes changed, cut short, lines of the font file shuffled), which must
 * be an error or a glyph, and never a fault: the sanitizers watch.
 */
#include <u.h>
#include <libc.h>
#include "gfx.h"

static char *dir;
static int damage;
static u32 rnd;

static struct {
	uchar	*p;
	long	n, at;
} files[4];

static u32
rand32(void)
{
	rnd = rnd * 1664525 + 1013904223;
	return rnd ^ rnd >> 16;
}

/* what font.c calls, for it: paths are under dir, and what's read may be damaged */
int
t_open(char *name, int mode)
{
	char path[1024];
	FILE *f;
	int fd;

	USED(mode);
	snprintf(path, sizeof path, "%s%s", dir, strncmp(name, "/lib/font", 9) == 0 ? name + 9 : name);
	if((f = fopen(path, "rb")) == nil)
		return -1;
	for(fd = 0; files[fd].p != nil; fd++)
		;
	fseek(f, 0, SEEK_END);
	files[fd].n = ftell(f);
	fseek(f, 0, SEEK_SET);
	files[fd].p = malloc(files[fd].n + 1);
	files[fd].at = 0;
	if((long)fread(files[fd].p, 1, files[fd].n, f) != files[fd].n)
		exit(2);
	fclose(f);
	if(damage && files[fd].n > 0){
		for(int i = rand32() % 4; i > 0; i--)
			files[fd].p[rand32() % (rand32() % 2 && files[fd].n > 200 ? 200 : files[fd].n)] = rand32();
		for(int i = rand32() % 3; i > 0; i--)
			files[fd].p[files[fd].n - 1 - rand32() % (files[fd].n > 1600 ? 1600 : files[fd].n)] = rand32();
		if(rand32() % 6 == 0)
			files[fd].n = rand32() % files[fd].n;
	}
	return fd;
}

long
t_read(int fd, void *buf, long n)
{
	if(n > files[fd].n - files[fd].at)
		n = files[fd].n - files[fd].at;
	if(n > 5000)
		n = 5000;
	memcpy(buf, files[fd].p + files[fd].at, n);
	files[fd].at += n;
	return n;
}

int
t_close(int fd)
{
	free(files[fd].p);
	files[fd].p = nil;
	return 0;
}

int
getfields(char *s, char **f, int max, int mult, const char *sep)
{
	int n;

	USED(mult);
	for(n = 0; n < max && (s = strtok(n == 0 ? s : nil, sep)) != nil; n++)
		f[n] = s;
	return n;
}

int
tokenize(char *s, char **f, int max)
{
	char *save;
	int n;

	n = 0;
	save = s;
	while(n < max){
		while(*save == ' ' || *save == '\t')
			save++;
		if(*save == 0)
			break;
		f[n++] = save;
		while(*save != 0 && *save != ' ' && *save != '\t')
			save++;
		if(*save != 0)
			*save++ = 0;
	}
	return n;
}

char*
smprint(const char *fmt, ...)
{
	char buf[1024];
	va_list a;

	va_start(a, fmt);
	vsnprintf(buf, sizeof buf, fmt, a);
	va_end(a);
	return strdup(buf);
}

static char *fonts[] = {"spleen/8x16", "spleen/16x32", "sans/14", "sans/14b", "unifont/16"};

/* how many runes it has: each drawn, at the edges too */
static int
all(Font *f, int step)
{
	Image *m;
	Glyph *g;
	char s[8];
	Rune k;
	int n;

	m = imgalloc(41, 40);
	n = 0;
	for(Rune r = 0; r <= 0x10FFFF; r += r < 0x10000 ? step : 0x1001){
		if(r >= 0xd800 && r < 0xe000)
			continue;
		g = fontglyph(f, r);
		n += g != &f->missing;
		k = r;
		s[runetochar(s, &k)] = 0;
		imgtext(m, (int)(rand32() % 60) - 20, (int)(rand32() % 60) - 20, f, 1, s, -1);
		imgcell(m, (int)(rand32() % 60) - 20, (int)(rand32() % 60) - 20, f, r, 1, 2);
		if(fontwidth(f, s, -1) != g->w && r != 0){
			printf("rune %x: width %d, not %d\n", r, fontwidth(f, s, -1), g->w);
			exit(1);
		}
	}
	imgfree(m);
	return n;
}

int
main(int argc, char **argv)
{
	/* what the fonts have: Unifont's runes are in every one of them */
	char name[64];
	int rounds, n, uni, opened;
	Font *f;

	if(argc != 4)
		return 1;
	dir = argv[1];
	rnd = atoi(argv[2]) * 7919 + 1;
	rounds = atoi(argv[3]);
	uni = 0;
	for(int i = (int)nelem(fonts) - 1; i >= 0; i--){
		snprintf(name, sizeof name, "/lib/font/%s.font", fonts[i]);
		if((f = fontopen(name)) == nil){
			printf("%s: can't be opened\n", name);
			return 1;
		}
		n = all(f, 1);
		if(uni == 0)
			uni = n;
		if(uni < 55000 || n < uni || fontglyph(f, 0x10ffff) != &f->missing || fontglyph(f, 0x7f) != &f->missing){
			printf("%s: %d runes\n", name, n);
			return 1;
		}
		fontfree(f);
	}
	damage = 1;
	opened = 0;
	for(int i = 0; i < rounds; i++){
		snprintf(name, sizeof name, "/lib/font/%s.font", fonts[rand32() % nelem(fonts)]);
		if((f = fontopen(name)) == nil)
			continue;
		opened++;
		all(f, 211);
		fontfree(f);
	}
	printf("%d runes; %d rounds damaged, %d of them opened\n", uni, rounds, opened);
	return 0;
}
