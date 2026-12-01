#include <u.h>
#include <libc.h>
#include <gfx.h>

/*
 * wintest: what a program in a window of Lantern's can do, checked
 * (docs/graphics.md, "How a program sees a window"), for the case os_wm2.
 *
 *	wintest text		output that's hard to show, for text to be read after
 *	wintest files file	in the window: its files used as a program would, and what came of it in file
 *	wintest scroll n	n lines, as fast as they go
 *	wintest draw n		the window's pixels drawn and flushed n times: the time, and flushes a second, in /tmp/draw
 *	wintest drag ms		from outside: window 1 dragged about by its title for so long: paints a second, and what one takes
 *	wintest shapes		libgfx's shapes, for a picture of them
 *	wintest fb		at the console: the screen taken, drawn on and given back (fb(3)); cursor n: a console cursor
 */

static int out;

static void
say(char *what, int ok)
{
	fprint(out, "%s: %s\n", what, ok ? "ok" : "bad");
}

static void
usage(void)
{
	fprint(2, "usage: wintest text | files file | scroll n | draw n | drag ms | shapes | fb | cursor n\n");
	exits("usage");
}

static void
text(void)
{
	/* a rune in pieces, and what isn't UTF-8 */
	write(1, "pieces \xe6", 8);
	write(1, "\x97", 1);
	write(1, "\xa5\xe6\x9c\xac\n", 6);
	write(1, "bad \xff\xc3(\n", 8);
	/* back over what's there, and not over the line above */
	print("abcdef\b\b\b \b\bXY\n\b\b\bup\n");
	/* a line begun again, a \r\n, and a count */
	print("twice\ronce\n\r\r\nreturn\r\n");
	for(int i = 0; i < 20; i++)
		print("%d%%\r", i * 5);
	print("done\n");
	print("a\tb\tc\n\ttab\n");
	print("%c%c%cnothing\n", 7, 0, 7);
	/* wide ones, two cells each, wrapped where they don't fit; and what no font has */
	print("a漢字かな混じりの長い行は窓の端で折り返す。b\n");
	print("한글 ℵ ☃ क \xf0\x9f\x94\xa5|\n");
	print("no newline");
}

static int
readnum(char *file, char *word)
{
	char buf[256], *p;
	long n;
	int fd;

	if((fd = open(file, OREAD)) < 0 || (n = read(fd, buf, sizeof buf - 1)) <= 0)
		return -1;
	close(fd);
	buf[n] = 0;
	p = strstr(buf, word);
	return p == nil ? -1 : atoi(p + strlen(word));
}

static int
put(char *file, char *s)
{
	int fd, r;

	if((fd = open(file, OWRITE)) < 0)
		return -1;
	r = write(fd, s, strlen(s)) == (long)strlen(s) ? 0 : -1;
	close(fd);
	return r;
}

static void
files(char *name)
{
	char buf[256];
	Event e;
	Win *w;
	u32 *p;
	int fd, bad;

	if((out = create(name, OWRITE, 0666)) < 0)
		sysfatal("%s: %r", name);
	say("no window is named 0", put("/n/lantern/0/ctl", "top") < 0);
	w = winopen("wintest", 320, 200);
	if(w == nil){
		fprint(out, "winopen: %r\n");
		exits("winopen");
	}
	say("its size is what was asked", w->w == 320 && w->h == 200 && readnum("/dev/win/ctl", "size ") == 320);
	say("kbd is open once", open("/dev/kbd", OREAD) < 0);
	say("mouse is open once", open("/dev/mouse", OREAD) < 0);
	bad = 0;
	for(p = w->img->pix; p < w->img->pix + 320*200; p++)
		if(*p != 0)
			bad = 1;
	say("new pixels are 0", !bad);
	imgfill(w->img, imgrect(w->img), 0xff0000ff);
	winflush(w, imgrect(w->img));
	say("flushed outside it", fprint(w->ctl, "flush -5 -5 2000 2000") > 0 && fprint(w->ctl, "flush 900 900 5 5") > 0);
	/* the size it begins with is told too */
	while(winevent(w, &e, 300))
		;
	fprint(out, "ready\n");
	put("/n/lantern/mouse", "m 400 300 0");		/* outside it, so not its */
	put("/n/lantern/mouse", "m 60 130 0");
	put("/n/lantern/mouse", "m 60 130 1");
	put("/n/lantern/mouse", "m 2 2 1");		/* dragged out: still its, till the button's up */
	put("/n/lantern/mouse", "m 2 2 0");
	put("/n/lantern/mouse", "m 1 1 0");
	put("/n/lantern/kbd", "d lshift\nd a A\nu a\nu lshift\nd enter\nu enter\nd lctl\nd c\nu c\nu lctl\n");
	while(winevent(w, &e, 500))
		switch(e.type){
		case Emouse:
			fprint(out, "mouse %d %d %d\n", e.x, e.y, e.buttons);
			break;
		case Ekey:
			fprint(out, "key %s %s %x\n", e.name, e.down ? "down" : "up", e.key);
			break;
		case Eresize:
			fprint(out, "resize\n");
			break;
		}
	winsize(w, 200, 260);
	if(!winevent(w, &e, 2000) || e.type != Eresize)
		fprint(out, "no resize: %d\n", e.type);
	say("resized", w->w == 200 && w->h == 260 && w->img->w == 200 && w->img->pix[0] == 0);
	imgfill(w->img, imgrect(w->img), 0xff00ff00);
	winflush(w, imgrect(w->img));
	/* twenty times over: each has its own pixels, and the old ones go */
	for(int i = 0; i < 20; i++){
		winsize(w, 200 + i, 260);
		while(w->w != 200 + i && winevent(w, &e, 2000))
			;
		imgfill(w->img, imgrect(w->img), 0xff00ff00);
	}
	say("resized often", w->w == 219);
	if((fd = open("/n/seg", OREAD)) >= 0){
		Dir *d;

		say("only one is kept", dirread(fd, &d) == 1);
		close(fd);
	}
	winclose(w);
	say("kbd is free again", (fd = open("/dev/kbd", OREAD)) >= 0);
	close(fd);
	say("a label", put("/dev/win/label", "a\tlabel\n") == 0);
	if((fd = open("/dev/win/label", OREAD)) >= 0){
		buf[read(fd, buf, sizeof buf - 1)] = 0;
		fprint(out, "label %s\n", buf);
		close(fd);
	}
	fprint(out, "done\n");
	exits(nil);
}

static void
scroll(int n)
{
	char s[64];
	vlong t;

	t = nsec();
	for(int i = 0; i < n; i++)
		print("%6d the quick brown fox jumps over the lazy dog\n", i);
	t = (nsec() - t) / 1000000;
	snprint(s, sizeof s, "%d lines in %lld ms: %lld a second\n", n, t, (vlong)n * 1000 / (t > 0 ? t : 1));
	print("%s", s);
	if((out = create("/tmp/scroll", OWRITE, 0666)) >= 0)
		fprint(out, "%s", s);
}

static void
draw(int n)
{
	vlong t;
	Win *w;

	if((w = winopen("draw", 0, 0)) == nil)
		sysfatal("winopen: %r");
	t = nsec();
	for(int i = 0; i < n; i++){
		imgfill(w->img, imgrect(w->img), 0xff000000 | i * 0x010305);
		winflush(w, imgrect(w->img));
	}
	t = (nsec() - t) / 1000000;
	if((out = create("/tmp/draw", OWRITE, 0666)) >= 0)
		fprint(out, "%d by %d: %d in %lld ms: %lld a second\n", w->w, w->h, n, t, (vlong)n * 1000 / (t > 0 ? t : 1));
	winclose(w);
}

static void
drag(int ms)
{
	vlong t, end;
	int fd, p0, ms0, p1, ms1;

	if((fd = open("/n/lantern/mouse", OWRITE)) < 0)
		sysfatal("%r");
	fprint(fd, "m 60 30 0");
	fprint(fd, "m 60 30 1");
	p0 = readnum("/n/lantern/stat", "paints ");
	ms0 = readnum("/n/lantern/stat", " ms ");
	t = nsec();
	end = t + (vlong)ms * 1000000;
	for(int i = 0; nsec() < end; i++){
		fprint(fd, "m %d %d 1", 60 + i % 50, 30 + i % 40);
		sleep(5);
	}
	t = (nsec() - t) / 1000000;
	p1 = readnum("/n/lantern/stat", "paints ") - p0;
	ms1 = readnum("/n/lantern/stat", " ms ") - ms0;
	fprint(fd, "m 60 30 1");
	fprint(fd, "m 60 30 0");
	print("%d paints in %lld ms: %lld a second, of %d us each\n", p1, t, (vlong)p1 * 1000 / (t > 0 ? t : 1), p1 > 0 ? ms1 * 1000 / p1 : 0);
}

static void
shapes(void)
{
	Point star[5] = {{300, 20}, {360, 180}, {220, 80}, {380, 80}, {240, 180}};
	Image *m;
	Event e;
	Win *w;

	if((w = winopen("shapes", 420, 320)) == nil)
		sysfatal("winopen: %r");
	m = w->img;
	imgfill(m, imgrect(m), 0xff203040);
	for(int i = 0; i < 12; i++)
		imgline(m, (Point){100, 100}, (Point){100 + (i < 6 ? 90 : -90) * (i % 6) / 5, 100 + (i % 2 ? 90 : -90)}, 1 + i % 4, 0xffe0c080);
	imgellipse(m, rectat(20, 200, 120, 80), 0, 0xffc04040);
	imgellipse(m, rectat(30, 210, 100, 60), 5, 0xffffffff);
	imgpoly(m, star, 5, 0xff40c060);
	imgborder(m, rectat(200, 200, 120, 90), 3, 0xff8080ff);
	imgblend(m, rectat(180, 180, 100, 60), 0x80ff8000);
	imgcopy(m, 330, 200, m, rectat(20, 200, 80, 100));
	imgscale(m, rectat(340, 10, 60, 60), m, rectat(0, 0, 200, 200));
	imgscale(m, rectat(340, 250, 70, 60), m, rectat(20, 200, 14, 12));
	imgtext(m, 10, 4, fontopen(nil), 0xffffffff, "shapes: é λ Ж ─┼─ 日本", -1);
	imgtext(m, 10, 22, fontopen("/lib/font/sans/14.font"), 0xffffffff, "Just fjord: ÀÉ çñ 日本", -1);
	imgtext(m, 10, 40, fontopen("/lib/font/sans/14b.font"), 0xffffffff, "Just fjord: ÀÉ çñ 日本", -1);
	imgtext(m, 250, 284, fontopen("/lib/font/spleen/16x32.font"), 0xffffff00, "日", -1);
	imgtext(m, 150, 280, fontopen("/lib/font/spleen/16x32.font"), 0xffffff00, "Torch", -1);
	winflush(w, imgrect(m));
	while(winevent(w, &e, -1) && e.type != Egone && !(e.type == Ekey && e.key == 'q'))
		;
	winclose(w);
}

/* the screen itself, with no Lantern: attached, held, and what may not be done meanwhile */
static void
screen(void)
{
	char buf[256];
	uchar px[4];
	u32 *p;
	int fd, w, h, stride;

	out = 1;
	w = readnum("/dev/fbctl", "mode ");
	stride = readnum("/dev/fbctl", "stride ");
	h = 0;
	if((fd = open("/dev/fbctl", OREAD)) >= 0){
		buf[read(fd, buf, sizeof buf - 1)] = 0;
		close(fd);
		h = atoi(strchr(buf + 5, ' '));
	}
	say("longer than it is", segattach(0, "fb", nil, (usize)stride * h * 2) == nil);
	if((p = segattach(0, "fb", nil, 0)) == nil){
		print("segattach: %r\n");
		exits("segattach");
	}
	print("attached again: %d %r\n", segattach(0, "fb", nil, 0) != nil);
	print("fb, to write: %d %r\n", open("/dev/fb", OWRITE) >= 0);
	print("the mode: %d %r\n", put("/dev/fbctl", "mode 640 480 32"));
	print("the mode it is: %d\n", put("/dev/fbctl", "mode 800 600 32"));
	print("segfree: %d %r\n", segfree(p, 4096));
	for(int y = 0; y < h; y++)
		for(int x = 0; x < w; x++)
			p[y * (stride/4) + x] = (x * 255 / w) << 16 | (y * 255 / h) << 8 | (x / 16 + y / 16) % 2 * 128;
	put("/dev/fbctl", "flush 0 0 4096 4096");
	fd = open("/dev/fb", OREAD);
	say("read back", pread(fd, px, 4, (vlong)stride * 100 + 200 * 4) == 4 && memcmp(px, &p[100 * (stride/4) + 200], 4) == 0);
	say("no more than there is", pread(fd, px, 4, (vlong)stride * h) == 0);
	close(fd);
	print("drawn\n");
	sleep(4000);
	say("detached", segdetach(p) == 0);
	say("had again", (p = segattach(0, "fb", nil, 0)) != nil);
	/* a child has it too, until it goes or execs; the last of them gives it back */
	if(fork() == 0){
		sleep(300);
		exits(nil);
	}
	segdetach(p);
	print("while a child has it: %d %r\n", segattach(0, "fb", nil, 0) != nil);
	waitpid();
	if((fd = open("/dev/fb", OWRITE)) < 0)
		print("after it: %r\n");
	say("a row", pwrite(fd, buf, sizeof buf, (vlong)stride * 10) == sizeof buf);
	say("over its end", pwrite(fd, buf, sizeof buf, (vlong)stride * h - 100) == 100);
	print("past it: %ld %r\n", pwrite(fd, buf, sizeof buf, (vlong)stride * h));
	close(fd);
}

static void
cursor(int n)
{
	uchar c[8 + 2*32*32/8];
	int fd, k;

	memset(c, 0, sizeof c);
	k = n * n / 8;
	c[0] = c[4] = 0xfe;		/* -2, -2 */
	c[1] = c[2] = c[3] = c[5] = c[6] = c[7] = 0xff;
	for(int y = 0; y < n && n > 0; y++)
		for(int x = 0; x <= y; x++)
			if(x == 0 || x == y || y == n-1)
				c[8 + k + y*(n/8) + x/8] |= 0x80 >> x%8;
			else
				c[8 + y*(n/8) + x/8] |= 0x80 >> x%8;
	if((fd = open("/dev/cursor", OWRITE)) < 0 || write(fd, c, n > 0 ? 8 + 2*k : 1) < 0)
		print("cursor: %r\n");
}

void
main(int argc, char **argv)
{
	int n;

	if(argc < 2)
		usage();
	n = argc > 2 ? atoi(argv[2]) : 0;
	if(strcmp(argv[1], "text") == 0)
		text();
	else if(strcmp(argv[1], "files") == 0 && argc == 3)
		files(argv[2]);
	else if(strcmp(argv[1], "scroll") == 0 && n > 0)
		scroll(n);
	else if(strcmp(argv[1], "draw") == 0 && n > 0)
		draw(n);
	else if(strcmp(argv[1], "drag") == 0 && n > 0)
		drag(n);
	else if(strcmp(argv[1], "shapes") == 0)
		shapes();
	else if(strcmp(argv[1], "fb") == 0)
		screen();
	else if(strcmp(argv[1], "cursor") == 0 && argc == 3)
		cursor(n);
	else
		usage();
	exits(nil);
}
