#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>
#include <gfx.h>
#include "dat.h"

/*
 * The windows: where they are, which is on top and which is current, and
 * what programs read from them. A docked window (a bar) has no frame: it's
 * across the screen at an edge, above the others, and never current; the
 * rest of the screen, freerect, is where the others are put.
 */

enum {
	Mindock	= 8,		/* a docked window's least height */
};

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
	if(w->dock)
		return w->r;
	return rectat(w->r.x0 + Border, w->r.y0 + Border + Title, w->w, w->h);
}

/* the window, frame and all, with its corner there */
static Rect
outer(Window *w, int x, int y)
{
	if(w->dock)
		return rectat(x, y, w->w, w->h);
	return frame(x, y, w->w, w->h);
}

Rect
closebox(Window *w)
{
	int n;

	if(w->dock)
		return rect(0, 0, 0, 0);
	n = Title - 8*scale;
	return rectat(w->r.x1 - (Border + Title + n)/2, w->r.y0 + (Border + Title - n)/2, n, n);
}

int
undocked(void)
{
	int n;

	n = 0;
	for(int i = 0; i < nstack; i++)
		n += !stack[i]->dock;
	return n;
}

Rect
freerect(void)
{
	Rect r;

	r = imgrect(scr);
	for(int i = 0; i < nstack; i++)
		if(stack[i]->dock && !stack[i]->hidden){
			if(stack[i]->dock == Dtop)
				r.y0 += stack[i]->h;
			else
				r.y1 -= stack[i]->h;
		}
	if(r.y1 - r.y0 < Minh + 2*Border + Title)
		r = imgrect(scr);	/* docked windows can't have it all */
	return r;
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
	char buf[128];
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
	if(w->told)
		watchsay(w->id, buf);
}

void
wincurrent(Window *w)
{
	Window *old;

	if(w == current || (w != nil && w->dock))
		return;
	old = current;
	current = w;
	if(old != nil){
		damage(old->r);
		textdamage(&old->t);
	}
	if(w != nil){
		w->attention = 0;
		damage(w->r);
		textdamage(&w->t);
		winchanged(w, "current\n");
	}
	wakepaint();
}

/* a program in it would be looked at: said in its title till it's current */
void
winattention(Window *w)
{
	if(w == current || w->dock || w->attention)
		return;
	w->attention = 1;
	damage(w->r);
	winchanged(w, "attention\n");
}

/* on top, but under the docked windows, which keep the order they were docked in */
void
wintop(Window *w)
{
	int i, top;

	i = place(w);
	if(i < 0 || w->dock)
		return;
	for(top = nstack-1; top > i && stack[top]->dock; top--)
		;
	if(i == top)
		return;
	memmove(&stack[i], &stack[i+1], (top - i) * sizeof stack[0]);
	stack[top] = w;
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
		if(!stack[i]->hidden && !stack[i]->dock){
			wincurrent(stack[i]);
			return;
		}
	wincurrent(nil);
}

/* where the docked windows are, and what's placed in what's left, again */
static void
relayout(void)
{
	Window *w;
	Rect r;
	int top, bottom, y;

	top = 0;
	bottom = scr->h;
	for(int i = 0; i < nstack; i++){
		w = stack[i];
		if(!w->dock || w->hidden)
			continue;
		if(w->dock == Dtop){
			y = top;
			top += w->h;
		}else{
			bottom -= w->h;
			y = bottom;
		}
		r = outer(w, 0, y);
		if(memcmp(&r, &w->r, sizeof r) == 0)
			continue;
		damage(w->r);
		w->r = r;
		damage(w->r);
		winchanged(w, "move %d %d\n", r.x0, r.y0);
	}
	for(int i = 0; i < nstack; i++)
		if(stack[i]->placed != Pnone)
			winplace(stack[i], stack[i]->placed);
}

void
winhide(Window *w, int hide)
{
	if(w->hidden == hide)
		return;
	w->hidden = hide;
	damage(w->r);
	winchanged(w, hide ? "hidden\n" : "shown\n");
	if(w->dock)
		relayout();
	if(hide && current == w){
		inputgone(w);
		another();
	}else if(current == nil)
		another();
}

void
winmove(Window *w, int x, int y)
{
	if(w->dock || (x == w->r.x0 && y == w->r.y0))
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

	if(w->dock){
		/* across the screen, and no more than half of it high */
		width = scr->w;
		if(height < Mindock)
			height = Mindock;
		if(height > scr->h / 2)
			height = scr->h / 2;
	}
	if(width < Minw)
		width = Minw;
	if(height < Minh && !w->dock)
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
	w->r = outer(w, w->r.x0, w->r.y0);
	damage(w->r);
	textsize(w);
	winchanged(w, "resize %d %d\n", width, height);
	if(w->dock)
		relayout();
	return 0;
}

/* the whole of freerect, or its left or right half; or where it was before */
void
winplace(Window *w, int how)
{
	Rect f, r;
	int was;

	if(w->dock || (how == Pnone && w->placed == Pnone))
		return;
	if(how == Pnone){
		r = w->before;
		w->placed = Pnone;
		winresize(w, r.x1 - r.x0 - 2*Border, r.y1 - r.y0 - 2*Border - Title);
		winmove(w, r.x0, r.y0);
		winchanged(w, "restore\n");
		return;
	}
	if(w->placed == Pnone)
		w->before = w->r;
	f = freerect();
	if(how == Pleft)
		f.x1 = f.x0 + (f.x1 - f.x0) / 2;
	else if(how == Pright)
		f.x0 += (f.x1 - f.x0) / 2;
	was = w->placed;
	w->placed = how;
	winresize(w, f.x1 - f.x0 - 2*Border, f.y1 - f.y0 - 2*Border - Title);
	winmove(w, f.x0, f.y0);
	if(how == Pmax && was != Pmax)
		winchanged(w, "max\n");
}

/*
 * Kept across the screen at an edge, h high (0: as high as it is), above
 * the other windows; or not.
 */
int
windock(Window *w, int edge, int h)
{
	Rect f;
	int old, i, width;

	old = w->dock;
	if(edge == old && (edge == Dnone || h <= 0 || h == w->h))
		return 0;
	inputgone(w);
	winplace(w, Pnone);
	if(edge == Dnone){
		/* a frame again, in what's left */
		damage(w->r);
		w->dock = Dnone;
		f = freerect();
		w->r = frame(f.x0, f.y0, w->w, w->h);
		width = f.x1 - f.x0 - 2*Border;
		if(winresize(w, width < w->w ? width : w->w, w->h) < 0)
			w->r = frame(f.x0, f.y0, w->w, w->h);
		damage(w->r);
		textdamage(&w->t);
		winchanged(w, "move %d %d\n", w->r.x0, w->r.y0);
		winchanged(w, "dock none\n");
		relayout();
		return 0;
	}
	damage(w->r);
	w->dock = edge;
	if(winresize(w, scr->w, h > 0 ? h : w->h) < 0){
		w->dock = old;
		return -1;
	}
	if(current == w){
		/* docked first, so that another() passes it over */
		current = nil;
		another();
	}
	if(old == Dnone){
		/* on top of everything */
		i = place(w);
		memmove(&stack[i], &stack[i+1], (nstack - 1 - i) * sizeof stack[0]);
		stack[nstack-1] = w;
	}
	if(w->hidden)
		winhide(w, 0);
	textdamage(&w->t);
	winchanged(w, edge == Dtop ? "dock top\n" : "dock bottom\n");
	relayout();
	return 0;
}

/* a place for a window of this size: each a little down and right of the last, till it wouldn't fit */
static void
findplace(int w, int h, int *x, int *y)
{
	static int n;
	Rect f;
	int dx, dy, step;

	f = freerect();
	dx = f.x1 - f.x0 - (w + 2*Border);
	dy = f.y1 - f.y0 - (h + 2*Border + Title);
	step = (16 + 28*n) * scale;
	*x = f.x0 + (dx > 0 ? step % (dx + 1) : 0);
	*y = f.y0 + (dy > 0 ? step % (dy + 1) : 0);
	n++;
}

void
setlabel(Window *w, char *s)
{
	char *p, old[Nlabel];

	strecpy(old, old + sizeof old, w->label);
	strecpy(w->label, w->label + sizeof w->label, s);
	for(p = w->label; *p != 0; p++)
		if((uchar)*p < ' ')
			*p = ' ';
	if(!w->hidden)
		damage(rect(w->r.x0, w->r.y0, w->r.x1, w->r.y0 + Border + Title));
	if(strcmp(old, w->label) != 0)
		winchanged(w, "label %s\n", w->label);
}

Window*
winnew(Rect r, char *cmd, int hide)
{
	Window *w;
	Rect f;
	int x, y, i;

	if(nstack >= Maxwin || nall >= (int)nelem(all)){
		werrstr("too many windows");
		return nil;
	}
	if(rectempty(r)){
		f = freerect();
		r = rectat(0, 0, Defcols * font->width + Scroll + 2*Pad, Defrows * font->height + 2*Pad);
		if(r.x1 > f.x1 - f.x0 - 2*Border)
			r.x1 = f.x1 - f.x0 - 2*Border;
		if(r.y1 > f.y1 - f.y0 - 2*Border - Title)
			r.y1 = f.y1 - f.y0 - 2*Border - Title;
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
	/* on top, under the docked windows */
	for(i = nstack++; i > 0 && stack[i-1]->dock; i--)
		stack[i] = stack[i-1];
	stack[i] = w;
	all[nall++] = w;
	textsize(w);
	if(!hide)
		damage(w->r);
	if((w->pid = spawn(w->id, cmd)) <= 0){
		windelete(w);
		werrstr("can't start a process");
		return nil;
	}
	w->told = 1;
	watchsay(w->id, "new\n");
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
	if(w->dock)
		relayout();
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
	if(!quitting && undocked() == 0){
		/* the last that isn't a bar: Lantern's done, and the bars go too */
		quitting = 1;
		while(nstack > 0)
			windelete(stack[nstack-1]);
	}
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
