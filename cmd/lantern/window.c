#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>
#include <gfx.h>
#include "dat.h"

/*
 * The windows: where they are, which is on top and which is current, and
 * what programs read from them.
 */

Window *stack[Maxwin];
int nstack;
Window *current;

static int nextid = 1;
static Window *all[Maxwin*4];	/* those deleted and still open somewhere too */
static int nall;

Rect
frame(int x, int y, int w, int h)
{
	return rectat(x, y, w + 2*Border, h + 2*Border + Title);
}

Rect
inside(Window *w)
{
	return rectat(w->r.x0 + Border, w->r.y0 + Border + Title, w->w, w->h);
}

Window*
winbyid(int id)
{
	for(int i = 0; i < nstack; i++)
		if(stack[i]->id == id)
			return stack[i];
	return nil;
}

Window*
winat(int x, int y)
{
	for(int i = nstack-1; i >= 0; i--)
		if(!stack[i]->hidden && recthas(stack[i]->r, x, y))
			return stack[i];
	return nil;
}

static int
place(Window *w)
{
	for(int i = 0; i < nstack; i++)
		if(stack[i] == w)
			return i;
	return -1;
}

void
winchanged(Window *w, const char *fmt, ...)
{
	char buf[64];
	va_list a;
	int n, k;

	va_start(a, fmt);
	vsnprint(buf, sizeof buf, fmt, a);
	va_end(a);
	n = strlen(w->changes);
	k = strlen(buf);
	/* told once of a run of the same kind of change: the last is how things are */
	if(n + k + 1 >= (int)sizeof w->changes)
		w->changes[0] = 0;
	strecpy(w->changes + strlen(w->changes), w->changes + sizeof w->changes, buf);
	waitread(w);
}

void
wincurrent(Window *w)
{
	Window *old;

	if(w == current)
		return;
	old = current;
	current = w;
	if(old != nil){
		damage(old->r);
		textdamage(&old->t);
	}
	if(w != nil){
		damage(w->r);
		textdamage(&w->t);
	}
	wakepaint();
}

void
wintop(Window *w)
{
	int i;

	i = place(w);
	if(i < 0 || i == nstack-1)
		return;
	memmove(&stack[i], &stack[i+1], (nstack - 1 - i) * sizeof stack[0]);
	stack[nstack-1] = w;
	damage(w->r);
}

void
winbottom(Window *w)
{
	int i;

	i = place(w);
	if(i <= 0)
		return;
	memmove(&stack[1], &stack[0], i * sizeof stack[0]);
	stack[0] = w;
	damage(w->r);
}

/* the topmost that can be current, when the one that was can't */
static void
another(void)
{
	for(int i = nstack-1; i >= 0; i--)
		if(!stack[i]->hidden){
			wincurrent(stack[i]);
			return;
		}
	wincurrent(nil);
}

void
winhide(Window *w, int hide)
{
	if(w->hidden == hide)
		return;
	w->hidden = hide;
	damage(w->r);
	winchanged(w, hide ? "hidden\n" : "shown\n");
	if(hide && current == w){
		inputgone(w);
		another();
	}else if(current == nil)
		another();
}

void
winmove(Window *w, int x, int y)
{
	if(x == w->r.x0 && y == w->r.y0)
		return;
	if(!w->hidden)
		damage(w->r);
	w->r = frame(x, y, w->w, w->h);
	if(!w->hidden)
		damage(w->r);
	winchanged(w, "move %d %d\n", x, y);
}

/* a name in #g for the program's pixels, w by h of them, made: 0, or -1 */
static int
makeseg(Window *w, int width, int height)
{
	char name[64];
	int fd;

	if(w->seg[0] != 0){
		snprint(name, sizeof name, "#g/%s", w->seg);
		remove(name);
		w->seg[0] = 0;
	}
	snprint(w->seg, sizeof w->seg, "lantern.%d.%d", w->id, ++w->gen);
	snprint(name, sizeof name, "#g/%s", w->seg);
	remove(name);		/* another Lantern's, killed before it could */
	if((fd = create(name, OREAD, DMDIR|0700)) < 0){
		w->seg[0] = 0;
		return -1;
	}
	close(fd);
	snprint(name, sizeof name, "#g/%s/ctl", w->seg);
	if((fd = open(name, OWRITE)) < 0 || fprint(fd, "size %lld", (vlong)width * height * 4) < 0){
		if(fd >= 0)
			close(fd);
		snprint(name, sizeof name, "#g/%s", w->seg);
		remove(name);
		w->seg[0] = 0;
		return -1;
	}
	close(fd);
	w->newseg = 1;
	wakepaint();
	return 0;
}

void
winimage(Window *w, char *buf, int size)
{
	int n;

	n = 0;
	for(int i = 0; i < nstack; i++)
		n += stack[i]->graphic;
	if(!w->graphic && n >= Maxgraphic){
		werrstr("too many graphical windows");
		buf[0] = 0;
		return;
	}
	if(!w->graphic || w->seg[0] == 0){
		if(makeseg(w, w->w, w->h) < 0){
			buf[0] = 0;
			return;
		}
		w->graphic = 1;
	}
	snprint(buf, size, "%s %d %d\n", w->seg, w->w, w->h);
}

/* the window is a text window again, as it was */
void
wintext(Window *w)
{
	char name[64];

	if(!w->graphic)
		return;
	w->graphic = 0;
	if(w->seg[0] != 0){
		snprint(name, sizeof name, "#g/%s", w->seg);
		remove(name);
		w->seg[0] = 0;
	}
	w->newseg = 1;		/* for the painter to let go of, and draw on its own pixels again */
	textdamage(&w->t);
}

int
winresize(Window *w, int width, int height)
{
	Image *m;

	if(width < Minw)
		width = Minw;
	if(height < Minh)
		height = Minh;
	if(width > Maxside || height > Maxside){
		werrstr("window too big");
		return -1;
	}
	if(width == w->w && height == w->h)
		return 0;
	if(w->graphic){
		if(makeseg(w, width, height) < 0){
			/* the old pixels' name went: it's the size it was, with none */
			return -1;
		}
	}else{
		if((m = imgalloc(width, height)) == nil)
			return -1;
		imgfree(w->img);
		w->img = m;
	}
	damage(w->r);
	w->w = width;
	w->h = height;
	w->r = frame(w->r.x0, w->r.y0, width, height);
	damage(w->r);
	textsize(w);
	winchanged(w, "resize %d %d\n", width, height);
	return 0;
}

/* a place for a window of this size: each a little down and right of the last, till it wouldn't fit */
static void
findplace(int w, int h, int *x, int *y)
{
	static int n;
	int dx, dy;

	dx = scr->w - (w + 2*Border);
	dy = scr->h - (h + 2*Border + Title);
	*x = dx > 0 ? (16 + 28*n) % (dx + 1) : 0;
	*y = dy > 0 ? (16 + 28*n) % (dy + 1) : 0;
	n++;
}

void
setlabel(Window *w, char *s)
{
	char *p;

	strecpy(w->label, w->label + sizeof w->label, s);
	for(p = w->label; *p != 0; p++)
		if((uchar)*p < ' ')
			*p = ' ';
	if(!w->hidden)
		damage(rect(w->r.x0, w->r.y0, w->r.x1, w->r.y0 + Border + Title));
}

Window*
winnew(Rect r, char *cmd, int hide)
{
	Window *w;
	int x, y;

	if(nstack >= Maxwin || nall >= (int)nelem(all)){
		werrstr("too many windows");
		return nil;
	}
	if(rectempty(r)){
		r = rectat(0, 0, Defcols * font->width + Scroll + 2*Pad, Defrows * font->height + 2*Pad);
		if(r.x1 > scr->w - 2*Border)
			r.x1 = scr->w - 2*Border;
		if(r.y1 > scr->h - 2*Border - Title)
			r.y1 = scr->h - 2*Border - Title;
		findplace(r.x1, r.y1, &x, &y);
		r = rectat(x, y, r.x1, r.y1);
	}
	if(r.x1 - r.x0 < Minw)
		r.x1 = r.x0 + Minw;
	if(r.y1 - r.y0 < Minh)
		r.y1 = r.y0 + Minh;
	if(r.x1 - r.x0 > Maxside || r.y1 - r.y0 > Maxside){
		werrstr("window too big");
		return nil;
	}
	if((w = mallocz(sizeof *w, 1)) == nil)
		return nil;
	w->id = nextid++;
	w->ref = 1;
	w->hidden = hide;
	w->w = r.x1 - r.x0;
	w->h = r.y1 - r.y0;
	w->r = frame(r.x0, r.y0, w->w, w->h);
	w->t.follow = 1;
	if((w->img = imgalloc(w->w, w->h)) == nil){
		free(w);
		return nil;
	}
	setlabel(w, cmd != nil && cmd[0] != 0 ? cmd : "rc");
	stack[nstack++] = w;
	all[nall++] = w;
	textsize(w);
	if(!hide)
		damage(w->r);
	if((w->pid = spawn(w->id, cmd)) <= 0){
		windelete(w);
		werrstr("can't start a process");
		return nil;
	}
	if(!hide)
		wincurrent(w);
	return w;
}

/* what it has that the painter doesn't still hold: freed once nothing has it */
void
winput(Window *w)
{
	if(--w->ref > 0)
		return;
	for(int i = 0; i < nall; i++)
		if(all[i] == w){
			all[i] = all[--nall];
			break;
		}
	textfree(&w->t);
	w->nextdead = dead;	/* the painter frees the rest */
	dead = w;
	wakepaint();
}

/*
 * The window goes from the screen. Its processes have the note hangup, and
 * what they're waiting for from it comes back as the end of the file.
 */
void
windelete(Window *w)
{
	char name[64];
	int i;

	if((i = place(w)) < 0)
		return;
	inputgone(w);
	damage(w->r);
	memmove(&stack[i], &stack[i+1], (nstack - 1 - i) * sizeof stack[0]);
	nstack--;
	w->gone = 1;
	if(current == w){
		current = nil;
		another();
	}
	winchanged(w, "deleted\n");
	if(w->pid > 0)
		postnote(PNGROUP, w->pid, "hangup");
	replyerr(&w->consr, nil);
	replyerr(&w->kbdr, nil);
	replyerr(&w->mouser, nil);
	replyerr(&w->waitr, nil);
	if(w->seg[0] != 0){
		snprint(name, sizeof name, "#g/%s", w->seg);
		remove(name);
		w->seg[0] = 0;
	}
	winput(w);
	if(nstack == 0)
		quitting = 1;
	wakepaint();
}

void
wininterrupt(Window *w)
{
	if(w->pid > 0)
		postnote(PNGROUP, w->pid, "interrupt");
}

/*
 * Requests: what's there is given to whoever has waited longest.
 */

/* one read, of keys typed but not shown, or a line unechoed: up to its newline */
static int
takeraw(Window *w, char *buf, int n)
{
	int k, i;

	k = 0;
	for(i = 0; i < w->nraw && k + runelen(w->rawq[i]) <= n; i++){
		k += runetochar(buf + k, &w->rawq[i]);
		if(w->rawq[i] == '\n' && !w->raw){
			i++;
			break;
		}
	}
	memmove(w->rawq, w->rawq + i, (w->nraw - i) * sizeof(Rune));
	w->nraw -= i;
	return k;
}

void
consread(Window *w)
{
	char buf[8192];
	int n, eof, max;

	while(w->consr.first != nil){
		max = w->consr.first->ifcall.count;
		if(max > (int)sizeof buf)
			max = sizeof buf;
		if(w->nraw > 0){
			n = takeraw(w, buf, max);
			if(n == 0)
				return;		/* no room for a rune: it's kept */
		}else{
			n = textinput(&w->t, buf, max, &eof);
			if(n < 0 || (n == 0 && !eof))
				return;
		}
		reply(&w->consr, buf, n);
	}
}

void
kbdread(Window *w)
{
	char *s;

	while(w->kbdr.first != nil && w->kr != w->kw){
		s = w->kbdq[w->kr++ % Nkbdq];
		reply(&w->kbdr, s, strlen(s));
	}
}

void
mouseread(Window *w)
{
	char buf[64];
	int i;

	while(w->mouser.first != nil && w->mr != w->mw){
		i = w->mr++ % Nmouseq;
		snprint(buf, sizeof buf, "m%11d %11d %11d %11u ", w->mouseq[i].x, w->mouseq[i].y, w->mouseq[i].b, w->mouseq[i].msec);
		reply(&w->mouser, buf, strlen(buf));
	}
}

void
waitread(Window *w)
{
	if(w->waitr.first != nil && w->changes[0] != 0){
		reply(&w->waitr, w->changes, strlen(w->changes));
		w->changes[0] = 0;
	}
}

/* the pointer's at x, y of the screen, with these buttons, and it's the window's to know */
void
winmouse(Window *w, int x, int y, int b)
{
	Rect r;
	int i, last;

	r = inside(w);
	x -= r.x0;
	y -= r.y0;
	last = (w->mw - 1) % Nmouseq;
	/* only moved, and the last did too: it takes its place */
	if(w->mw - w->mr >= 2 && w->mouseq[last].b == b && w->mouseq[(w->mw - 2) % Nmouseq].b == b)
		i = last;
	else if(w->mw - w->mr == Nmouseq)
		i = last;
	else
		i = w->mw++ % Nmouseq;
	w->mouseq[i].x = x;
	w->mouseq[i].y = y;
	w->mouseq[i].b = b;
	w->mouseq[i].msec = msec();
	w->lastb = b;
	mouseread(w);
}

void
winkbd(Window *w, char *line)
{
	if(w->kw - w->kr == Nkbdq)
		return;
	strecpy(w->kbdq[w->kw % Nkbdq], w->kbdq[w->kw % Nkbdq] + Nkbdl, line);
	w->kw++;
	kbdread(w);
}
