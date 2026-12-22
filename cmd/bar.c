#include <u.h>
#include <libc.h>
#include <gfx.h>

/*
 * bar [-t seconds]: Lantern's windows as a row of buttons, docked across
 * the top of the screen (window(1)). New at the left, the time (UTC) at
 * the right; -t stops it at that time, as clock's does. A click on
 * a window's button makes it current and shows it, and on the current
 * one's hides it. What it knows it learns from /n/lantern: each window's
 * files once, and then /n/lantern/wait, which a second process reads,
 * waking this one with winwake.
 */

enum {
	High	= 24,		/* times Lantern's scale */
	Maxitem	= 64,
	Nlabel	= 64,
	Wide	= 180,		/* a button's most */
	Gap	= 4,
};

/* Lantern's colours (its dat.h) */
enum {
	Cbg	= 0xff221d1a,
	Cfg	= 0xffe8dccb,
	Cbutton	= 0xff463d36,
	Cbuttext = 0xffb8aa98,
	Ccur	= 0xffc8641e,
	Ccurtext = 0xff14110f,
	Chidden	= 0xff6e5f50,
	Cattn	= 0xffe8a04a,
};

typedef struct Item Item;
struct Item {
	int	id;
	char	label[Nlabel];
	int	hidden;
	int	attention;
	int	dock;
	Rect	r;		/* its button, as last drawn */
};

static Lock lk;
static Item items[Maxitem];
static int nitem;
static int current;		/* its id */
static Win *win;
static Font *font;
static int scale = 1;
static Rect newr;
static vlong still = -1;	/* -t's */

static Item*
find(int id)
{
	for(int i = 0; i < nitem; i++)
		if(items[i].id == id)
			return &items[i];
	return nil;
}

/* a small file's text: "" if it can't be read */
static void
readfile(char *name, char *buf, int n)
{
	int fd;
	long k;

	buf[0] = 0;
	if((fd = open(name, OREAD)) < 0)
		return;
	k = read(fd, buf, n - 1);
	close(fd);
	buf[k > 0 ? k : 0] = 0;
}

/* window id as its files say it is now */
static void
learn(int id)
{
	char name[64], buf[512], *l[12];
	Item *it;
	int n;

	if((it = find(id)) == nil){
		if(nitem == Maxitem)
			return;
		it = &items[nitem++];
		memset(it, 0, sizeof *it);
		it->id = id;
	}
	snprint(name, sizeof name, "/n/lantern/%d/label", id);
	readfile(name, it->label, sizeof it->label);
	snprint(name, sizeof name, "/n/lantern/%d/ctl", id);
	readfile(name, buf, sizeof buf);
	n = getfields(buf, l, nelem(l), 1, "\n");
	for(int i = 0; i < n; i++){
		if(strcmp(l[i], "hidden") == 0)
			it->hidden = 1;
		else if(strcmp(l[i], "shown") == 0)
			it->hidden = 0;
		else if(strcmp(l[i], "current") == 0)
			current = id;
		else if(strcmp(l[i], "attention") == 0)
			it->attention = 1;
		else if(strncmp(l[i], "dock ", 5) == 0)
			it->dock = 1;
	}
}

static void
forget(int id)
{
	Item *it;

	if((it = find(id)) == nil)
		return;
	*it = items[--nitem];
	if(current == id)
		current = 0;
}

/* every window, from the start */
static void
scan(void)
{
	Dir *d;
	long n;
	int fd;

	nitem = 0;
	current = 0;
	if((fd = open("/n/lantern", OREAD)) < 0)
		return;
	while((n = dirread(fd, &d)) > 0){
		for(long i = 0; i < n; i++)
			if(d[i].name[0] >= '1' && d[i].name[0] <= '9')
				learn(atoi(d[i].name));
		free(d);
	}
	close(fd);
}

/* by number, as they were made */
static void
sort(void)
{
	Item t;

	for(int i = 1; i < nitem; i++)
		for(int j = i; j > 0 && items[j-1].id > items[j].id; j--){
			t = items[j];
			items[j] = items[j-1];
			items[j-1] = t;
		}
}

/* a line of /n/lantern/wait: "id change" */
static void
change(char *line)
{
	char *p;
	Item *it;
	int id;

	if(strcmp(line, "overflow") == 0){
		scan();
		return;
	}
	id = strtol(line, &p, 10);
	if(*p++ != ' ')
		return;
	if(strcmp(p, "new") == 0){
		learn(id);
		return;
	}
	if(strcmp(p, "deleted") == 0){
		forget(id);
		return;
	}
	if((it = find(id)) == nil)
		return;
	if(strncmp(p, "label ", 6) == 0)
		snprint(it->label, sizeof it->label, "%s", p + 6);
	else if(strcmp(p, "current") == 0){
		current = id;
		it->attention = 0;
	}else if(strcmp(p, "hidden") == 0){
		it->hidden = 1;
		if(current == id)
			current = 0;
	}else if(strcmp(p, "shown") == 0)
		it->hidden = 0;
	else if(strcmp(p, "attention") == 0)
		it->attention = 1;
	else if(strncmp(p, "dock ", 5) == 0)
		it->dock = strcmp(p + 5, "none") != 0;
}

/* the second process: what wait says, into the model */
static void
watcher(int fd)
{
	char buf[4096], *l[64];
	long n;
	int k;

	while((n = read(fd, buf, sizeof buf - 1)) > 0){
		buf[n] = 0;
		k = getfields(buf, l, nelem(l), 1, "\n");
		lock(&lk);
		for(int i = 0; i < k; i++)
			change(l[i]);
		unlock(&lk);
		winwake(win);
	}
	exits(nil);
}

static void
text(Image *m, int x, int y, u32 fg, u32 bg, char *s, int max)
{
	Image *t;
	Rect clip;
	int w;

	clip = m->clip;
	m->clip = rectisect(clip, rect(x, y, x + max, y + font->height * scale));
	if(scale == 1)
		imgtext(m, x, y, font, fg, s, -1);
	else if((w = fontwidth(font, s, -1)) > 0 && (t = imgalloc(w, font->height)) != nil){
		imgfill(t, imgrect(t), bg);
		imgtext(t, 0, 0, font, fg, s, -1);
		imgscale(m, rectat(x, y, w * scale, font->height * scale), t, imgrect(t));
		imgfree(t);
	}
	m->clip = clip;
}

static void
draw(void)
{
	char clock[8];
	Image *m;
	Item *it;
	Tm *tm;
	int x, y, w, n, room, wide, h, pad;
	u32 bg, fg;

	m = win->img;
	h = m->h;
	pad = Gap * scale;
	y = (h - font->height * scale) / 2;
	imgfill(m, imgrect(m), Cbg);
	/* New */
	w = fontwidth(font, "New", -1) * scale + 4*pad;
	newr = rect(pad, 2*scale, pad + w, h - 2*scale);
	imgfill(m, newr, Cbutton);
	text(m, newr.x0 + 2*pad, y, Cfg, Cbutton, "New", w);
	/* the time */
	tm = gmtime(still >= 0 ? still : time(nil));
	snprint(clock, sizeof clock, "%02d:%02d", tm->hour, tm->min);
	wide = fontwidth(font, clock, -1) * scale;
	text(m, m->w - wide - 2*pad, y, Cfg, Cbg, clock, wide);
	/* the windows */
	lock(&lk);
	sort();
	n = 0;
	for(int i = 0; i < nitem; i++)
		n += !items[i].dock;
	room = m->w - wide - 4*pad - newr.x1 - pad;
	wide = n > 0 ? room / n - pad : 0;
	if(wide > Wide * scale)
		wide = Wide * scale;
	x = newr.x1 + 2*pad;
	for(int i = 0; i < nitem; i++){
		it = &items[i];
		it->r = rect(0, 0, 0, 0);
		if(it->dock || wide < 8*scale)
			continue;
		it->r = rect(x, 2*scale, x + wide, h - 2*scale);
		x += wide + pad;
		bg = it->id == current ? Ccur : it->hidden ? Cbg : Cbutton;
		fg = it->id == current ? Ccurtext : it->attention ? Cattn : it->hidden ? Chidden : Cbuttext;
		imgfill(m, it->r, bg);
		if(it->hidden)
			imgborder(m, it->r, scale, Cbutton);
		if(it->attention)
			imgfill(m, rectat(it->r.x0 + pad, (h - 6*scale)/2, 6*scale, 6*scale), Cattn);
		text(m, it->r.x0 + 2*pad + (it->attention ? 6*scale : 0), y, fg, bg, it->label, wide - 3*pad - (it->attention ? 6*scale : 0));
	}
	unlock(&lk);
	winflush(win, imgrect(m));
}

static void
ctl(int id, char *msg)
{
	char name[64];
	int fd;

	snprint(name, sizeof name, "/n/lantern/%d/ctl", id);
	if((fd = open(name, OWRITE)) < 0)
		return;
	write(fd, msg, strlen(msg));
	close(fd);
}

static void
click(int x, int y)
{
	Item *it;
	int id, cur, fd;

	if(recthas(newr, x, y)){
		if((fd = open("/n/lantern/new", OWRITE)) >= 0){
			fprint(fd, "new");
			close(fd);
		}
		return;
	}
	id = 0;
	lock(&lk);
	for(int i = 0; i < nitem; i++){
		it = &items[i];
		if(recthas(it->r, x, y))
			id = it->id;
	}
	cur = current;
	unlock(&lk);
	if(id == 0)
		return;
	if(id == cur)
		ctl(id, "hidden");
	else
		ctl(id, "current\ntop\n");
}

/* Lantern's scale, from /n/lantern/ctl's "# scale S" */
static int
getscale(void)
{
	char buf[256], *l[8], *f[4];
	int n;

	readfile("/n/lantern/ctl", buf, sizeof buf);
	n = getfields(buf, l, nelem(l), 1, "\n");
	for(int i = 0; i < n; i++)
		if(tokenize(l[i], f, nelem(f)) == 3 && strcmp(f[0], "#") == 0 && strcmp(f[1], "scale") == 0 && atoi(f[2]) > 0)
			return atoi(f[2]);
	return 1;
}

static void
usage(void)
{
	fprint(2, "usage: bar [-t seconds]\n");
	exits("usage");
}

void
main(int argc, char **argv)
{
	Event e;
	long ms;
	int fd, last, pid;

	ARGBEGIN{
	case 't':
		still = strtol(EARGF(usage()), nil, 10);
		break;
	default:
		usage();
	}ARGEND
	USED(argv);
	if(argc != 0)
		usage();
	if((font = fontopen("/lib/font/sans/14.font")) == nil && (font = fontopen(nil)) == nil)
		sysfatal("the font: %r");
	scale = getscale();
	/* wait first: what happens while the windows are read is told after */
	if((fd = open("/n/lantern/wait", OREAD)) < 0)
		sysfatal("/n/lantern/wait: %r");
	if((win = winopen("bar", 0, 0)) == nil)
		sysfatal("no window: %r");
	fprint(win->ctl, "dock top %d", High * scale);
	scan();
	switch(pid = rfork(RFPROC|RFMEM|RFNOWAIT)){
	case -1:
		sysfatal("rfork: %r");
	case 0:
		watcher(fd);
	}
	/* fd stays open: the watcher shares this fd table (no RFFDG), and a close here would be its too */
	last = 0;
	draw();
	for(;;){
		ms = 60000 - (time(nil) % 60) * 1000;
		if(!winevent(win, &e, ms)){
			draw();
			continue;
		}
		if(e.type == Egone)
			break;
		if(e.type == Emouse){
			if((e.buttons & 1) && !(last & 1))
				click(e.x, e.y);
			last = e.buttons;
			continue;
		}
		if(e.type == Eresize || e.type == Ewake)
			draw();
	}
	postnote(PNPROC, pid, "kill");
	winclose(win);
	exits(nil);
}
