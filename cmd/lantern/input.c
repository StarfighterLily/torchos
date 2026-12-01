#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>
#include <gfx.h>
#include "dat.h"

/*
 * The keyboard and the mouse. Keys go to the current window; with Super
 * held they're Lantern's. The mouse is a machine with a state: what the
 * button that's down is for, or what the next press will be.
 */

enum {
	Sidle,
	Smenu,			/* the menu's up, its button held */
	Spick,			/* the next press chooses a window (for pickfor) */
	Ssweep,			/* the next press begins sweeping a rectangle out */
	Ssweeping,
	Smoving,
	Sresizing,
	Sselecting,
	Sbar,			/* in a scroll bar */
	Sgrab,			/* the window's own: it had the press */
	Swait,			/* till every button's up */

	Doubleclick = 400,	/* ms */
	Wheelrows = 3,
	Maxitems = Maxwin + 8,
};

/* the main menu's, before the hidden windows */
enum {
	Mnew,
	Mresize,
	Mmove,
	Mdelete,
	Mhide,
	Nmain,
};
static char *mainmenu[] = {"New", "Resize", "Move", "Delete", "Hide"};

enum {
	Mcut,
	Mpaste,
	Msnarf,
	Msend,
	Nedit,
};
static char *editmenu[] = {"Cut", "Paste", "Snarf", "Send"};

int mousex, mousey;

static int state;
static int buttons;		/* the last event's */
static int menubutton;		/* which holds the menu up */
static int menumain;
static Window *hid[Maxwin];	/* the windows the menu's last items are */
static char *items[Maxitems];
static int pickfor;
static Window *target;		/* what's being moved, resized, swept for, selected in */
static int ox, oy;		/* where it began */
static Rect orect;
static int edgex, edgey;	/* which edges are being dragged: -1, 0, 1 */
static int anchor;
static u32 clickms;
static int clickq;
static Window *clickwin;

static int kmods;

u32
msec(void)
{
	return nsec() / 1000000;
}

static void
showoutline(Rect r)
{
	damage(outline);
	outline = r;
	damage(outline);
}

static void
idle(void)
{
	state = Sidle;
	target = nil;
	setcursor(Curarrow);
	showoutline(rect(0, 0, 0, 0));
}

void
inputgone(Window *w)
{
	if(clickwin == w)
		clickwin = nil;
	for(int i = 0; i < Maxwin; i++)
		if(hid[i] == w)
			hid[i] = nil;
	if(target == w){
		idle();
		if(buttons & 7)
			state = Swait;
	}
}

/*
 * The menus.
 */
static void
menuup(int x, int y, int b, int main)
{
	int wide, w;

	menumain = main;
	menubutton = b;
	nmenu = 0;
	if(main){
		for(int i = 0; i < Nmain; i++)
			items[nmenu++] = mainmenu[i];
		for(int i = 0; i < nstack; i++)
			if(stack[i]->hidden){
				hid[nmenu - Nmain] = stack[i];
				items[nmenu++] = stack[i]->label;
			}
	}else
		for(int i = 0; i < Nedit; i++)
			items[nmenu++] = editmenu[i];
	menuitems = items;
	wide = 0;
	for(int i = 0; i < nmenu; i++)
		if((w = fontwidth(uifont, items[i], -1)) > wide)
			wide = w;
	menusel = -1;
	menurect = rectat(x - wide/2 - 10, y - 8, wide + 20, nmenu * (uifont->height + 4) + 8);
	if(menurect.x1 > scr->w)
		menurect = rectat(scr->w - (menurect.x1 - menurect.x0), menurect.y0, menurect.x1 - menurect.x0, menurect.y1 - menurect.y0);
	if(menurect.y1 > scr->h)
		menurect = rectat(menurect.x0, scr->h - (menurect.y1 - menurect.y0), menurect.x1 - menurect.x0, menurect.y1 - menurect.y0);
	if(menurect.x0 < 0)
		menurect = rectat(0, menurect.y0, menurect.x1 - menurect.x0, menurect.y1 - menurect.y0);
	if(menurect.y0 < 0)
		menurect = rectat(menurect.x0, 0, menurect.x1 - menurect.x0, menurect.y1 - menurect.y0);
	state = Smenu;
	damage(menurect);
}

static void
menumove(int x, int y)
{
	int s;

	s = -1;
	if(recthas(rectinset(menurect, 2), x, y) && y >= menurect.y0 + 4)
		s = (y - menurect.y0 - 4) / (uifont->height + 4);
	if(s >= nmenu)
		s = -1;
	if(s != menusel){
		menusel = s;
		damage(menurect);
	}
}

static void
pick(int what)
{
	pickfor = what;
	state = Spick;
	setcursor(Curtarget);
}

static void
sweep(Window *w)
{
	target = w;
	state = Ssweep;
	setcursor(Curcross);
}

static void
menudown(void)
{
	Window *w;
	int s;

	s = menusel;
	damage(menurect);
	menurect = rect(0, 0, 0, 0);
	menuitems = nil;
	state = Sidle;
	if(s < 0)
		return;
	if(!menumain){
		if(current == nil || current->graphic)
			return;
		switch(s){
		case Mcut:
			textcut(current);
			break;
		case Mpaste:
			textpaste(current);
			break;
		case Msnarf:
			textsnarf(current);
			break;
		case Msend:
			textsend(current);
			break;
		}
		return;
	}
	switch(s){
	case Mnew:
		sweep(nil);
		break;
	case Mresize:
	case Mmove:
	case Mdelete:
	case Mhide:
		pick(s);
		break;
	default:
		if((w = hid[s - Nmain]) != nil){
			winhide(w, 0);
			wintop(w);
			wincurrent(w);
		}
	}
}

/*
 * Sweeping, moving, resizing.
 */
static Rect
between(int x0, int y0, int x1, int y1)
{
	return rect(x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, x0 < x1 ? x1 : x0, y0 < y1 ? y1 : y0);
}

/* the window's inside, for a rectangle swept on the screen: none if it's too small to have been meant */
static Rect
swept(Rect r)
{
	Rect in;

	if(r.x1 - r.x0 < 32 || r.y1 - r.y0 < 32)
		return rect(0, 0, 0, 0);
	in = rectat(r.x0, r.y0, r.x1 - r.x0 - 2*Border, r.y1 - r.y0 - 2*Border - Title);
	if(in.x1 - in.x0 < Minw)
		in.x1 = in.x0 + Minw;
	if(in.y1 - in.y0 < Minh)
		in.y1 = in.y0 + Minh;
	return in;
}

static void
sweepdone(int x, int y)
{
	Window *w;
	Rect r;
	int px, py;

	r = swept(between(ox, oy, x, y));
	w = target;
	idle();
	if(w != nil){
		if(rectempty(r) || winresize(w, r.x1 - r.x0, r.y1 - r.y0) < 0)
			return;
		winmove(w, r.x0, r.y0);
		wintop(w);
		wincurrent(w);
		return;
	}
	if(rectempty(r)){
		/* only a click: the usual size, there if it fits */
		if((w = winnew(r, nil, 0)) == nil)
			return;
		px = ox;
		py = oy;
		if(px + (w->r.x1 - w->r.x0) > scr->w)
			px = scr->w - (w->r.x1 - w->r.x0);
		if(py + (w->r.y1 - w->r.y0) > scr->h)
			py = scr->h - (w->r.y1 - w->r.y0);
		winmove(w, px < 0 ? 0 : px, py < 0 ? 0 : py);
		return;
	}
	winnew(r, nil, 0);
}

static void
startmove(Window *w, int x, int y)
{
	target = w;
	ox = x - w->r.x0;
	oy = y - w->r.y0;
	state = Smoving;
}

static void
startresize(Window *w, int x, int y)
{
	target = w;
	orect = w->r;
	ox = x;
	oy = y;
	edgex = x < w->r.x0 + Corner ? -1 : x >= w->r.x1 - Corner ? 1 : 0;
	edgey = y < w->r.y0 + Corner ? -1 : y >= w->r.y1 - Corner ? 1 : 0;
	state = Sresizing;
}

/* what the window being resized would be */
static Rect
resized(int x, int y)
{
	Rect r;
	int minw, minh;

	r = orect;
	minw = Minw + 2*Border;
	minh = Minh + 2*Border + Title;
	if(edgex < 0){
		r.x0 += x - ox;
		if(r.x1 - r.x0 < minw)
			r.x0 = r.x1 - minw;
	}else if(edgex > 0){
		r.x1 += x - ox;
		if(r.x1 - r.x0 < minw)
			r.x1 = r.x0 + minw;
	}
	if(edgey < 0){
		r.y0 += y - oy;
		if(r.y1 - r.y0 < minh)
			r.y0 = r.y1 - minh;
	}else if(edgey > 0){
		r.y1 += y - oy;
		if(r.y1 - r.y0 < minh)
			r.y1 = r.y0 + minh;
	}
	return r;
}

static void
picked(Window *w, int x, int y)
{
	int what;

	what = pickfor;
	idle();
	state = Swait;
	if(w == nil)
		return;
	switch(what){
	case Mresize:
		sweep(w);
		state = Swait;
		pickfor = -1;		/* once the button's up, the sweep */
		break;
	case Mmove:
		wintop(w);
		wincurrent(w);
		startmove(w, x, y);
		break;
	case Mdelete:
		windelete(w);
		break;
	case Mhide:
		winhide(w, 1);
		break;
	}
}

/* the scroll bar: left back, right forward, by as much as the mouse is down it; middle to there */
static void
bar(Window *w, int y, int b)
{
	int rows;

	rows = (y - inside(w).y0) / font->height;
	if(rows < 1)
		rows = 1;
	if(b & 2)
		textscrollto(w, y - inside(w).y0, w->h);
	else
		textscroll(w, b & 1 ? -rows : rows);
}

/* a button has gone down, with none down before */
static void
press(int x, int y, int b)
{
	Window *w;
	Rect in;
	int q;

	w = winat(x, y);
	in = w != nil ? inside(w) : rect(0, 0, 0, 0);
	/* a program's own, when it's current and has opened the mouse */
	if(w != nil && w == current && w->nmouse > 0 && recthas(in, x, y)){
		target = w;
		state = Sgrab;
		winmouse(w, x, y, b);
		return;
	}
	if(b & 24){
		if(w != nil && !w->graphic)
			textscroll(w, b & 8 ? -Wheelrows : Wheelrows);
		return;
	}
	if(b & 4){
		if(w != nil && !w->graphic && recthas(rectat(in.x0, in.y0, Scroll, in.y1 - in.y0), x, y)){
			bar(w, y, b);
			state = Swait;
			return;
		}
		menuup(x, y, 4, 1);
		return;
	}
	if(b & 2){
		if(w != nil && w == current && !w->graphic && recthas(in, x, y)){
			if(x < in.x0 + Scroll){
				bar(w, y, b);
				target = w;
				state = Sbar;
				return;
			}
			menuup(x, y, 2, 0);
		}else
			state = Swait;
		return;
	}
	if(w == nil){
		state = Swait;
		return;
	}
	if(w != current || stack[nstack-1] != w){
		wintop(w);
		wincurrent(w);
	}
	if(!recthas(in, x, y)){
		if(y >= w->r.y0 + Border && y < in.y0 && x >= in.x0 && x < in.x1)
			startmove(w, x, y);
		else
			startresize(w, x, y);
		return;
	}
	if(w->graphic){
		state = Swait;
		return;
	}
	if(x < in.x0 + Scroll){
		bar(w, y, b);
		state = Swait;
		return;
	}
	q = textat(w, x - in.x0, y - in.y0);
	if(w == clickwin && q == clickq && msec() - clickms < Doubleclick){
		textword(w, q);
		clickwin = nil;
		state = Swait;
		return;
	}
	clickwin = w;
	clickq = q;
	clickms = msec();
	anchor = q;
	target = w;
	textselect(w, q, q);
	state = Sselecting;
}

void
mouseevent(int x, int y, int b)
{
	Window *w;
	Rect r, in;
	int was;

	if(x >= scr->w)
		x = scr->w - 1;
	if(y >= scr->h)
		y = scr->h - 1;
	if(x < 0)
		x = 0;
	if(y < 0)
		y = 0;
	mousex = x;
	mousey = y;
	movecursor(x, y);
	was = buttons;
	buttons = b;
	switch(state){
	case Sidle:
		if(b != 0 && was == 0)
			press(x, y, b);
		else if(b != 0 && (b & 24) && !(was & 24))
			press(x, y, b);
		else if(current != nil && current->nmouse > 0 && recthas(inside(current), x, y) && winat(x, y) == current)
			winmouse(current, x, y, b);
		break;
	case Smenu:
		menumove(x, y);
		if(!(b & menubutton))
			menudown();
		if(b != 0 && state == Sidle)
			state = Swait;
		break;
	case Spick:
		if((b & 7) && !(was & 7))
			picked(winat(x, y), x, y);
		break;
	case Ssweep:
		if((b & 7) && !(was & 7)){
			ox = x;
			oy = y;
			state = Ssweeping;
		}
		break;
	case Ssweeping:
		if(!(b & 7))
			sweepdone(x, y);
		else
			showoutline(between(ox, oy, x, y));
		break;
	case Smoving:
		winmove(target, x - ox, y - oy);
		if(!(b & 7))
			idle();
		break;
	case Sresizing:
		r = resized(x, y);
		if(b & 7){
			showoutline(r);
			break;
		}
		w = target;
		idle();
		if(winresize(w, r.x1 - r.x0 - 2*Border, r.y1 - r.y0 - 2*Border - Title) == 0)
			winmove(w, r.x0, r.y0);
		break;
	case Sselecting:
		in = inside(target);
		if(y < in.y0 || y >= in.y1)
			textscroll(target, y < in.y0 ? -1 : 1);
		textselect(target, anchor, textat(target, x - in.x0, y - in.y0));
		if(!(b & 7))
			idle();
		break;
	case Sbar:
		if(b & 2)
			textscrollto(target, y - inside(target).y0, target->h);
		else
			idle();
		break;
	case Sgrab:
		winmouse(target, x, y, b);
		if(b == 0)
			idle();
		break;
	case Swait:
		if(!(b & 7)){
			if(target != nil && pickfor == -1){
				state = Ssweep;
				pickfor = 0;
			}else
				idle();
		}
		break;
	}
}

/* the next window, from the bottom of the stack, is on top and current */
static void
nextwindow(void)
{
	for(int i = 0; i < nstack; i++)
		if(!stack[i]->hidden && stack[i] != current){
			wincurrent(stack[i]);
			wintop(stack[i]);
			return;
		}
}

void
kbdevent(char *line)
{
	Event ev;
	int iskey;

	iskey = kbdline(line, &kmods, &ev);
	if(iskey && (kmods & Msuper)){
		if(!ev.down)
			return;
		if(ev.key == '\n')
			winnew(rect(0, 0, 0, 0), nil, 0);
		else if(ev.key == '\t')
			nextwindow();
		else if(ev.key == 'q' || ev.key == 'Q'){
			if(current != nil)
				windelete(current);
		}
		return;
	}
	if(iskey && ev.down && ev.key == Kesc && (state == Ssweep || state == Ssweeping || state == Spick || state == Sresizing)){
		idle();
		if(buttons & 7)
			state = Swait;
		return;
	}
	if(current == nil)
		return;
	if(current->nkbd > 0){
		winkbd(current, line);
		return;
	}
	if(iskey && ev.down)
		textkey(current, ev.key, kmods & Mshift);
}

void
kbdproc(void)
{
	char buf[256], line[Nkbdl], *p, *e;
	long n;
	int fd;

	if((fd = open("/dev/kbd", OREAD)) < 0)
		sysfatal("/dev/kbd: %r");
	while((n = read(fd, buf, sizeof buf - 1)) > 0){
		buf[n] = 0;
		srvlock(&fs);
		for(p = buf; *p != 0; p = e){
			e = strchr(p, '\n');
			e = e != nil ? e + 1 : p + strlen(p);
			snprint(line, sizeof line, "%.*s", (int)(e - p), p);
			kbdevent(line);
		}
		srvunlock(&fs);
	}
	exits(nil);
}

void
mouseproc(void)
{
	char buf[64], *f[6];
	long n;
	int fd;

	if((fd = open("/dev/mouse", ORDWR)) < 0)
		sysfatal("/dev/mouse: %r");
	/* in the middle to begin with: wherever it was, nobody could see it */
	fprint(fd, "m %d %d", mousex, mousey);
	while((n = read(fd, buf, sizeof buf - 1)) > 0){
		buf[n] = 0;
		if(getfields(buf, f, nelem(f), 1, " ") < 4)
			continue;
		srvlock(&fs);
		mouseevent(atoi(f[1]), atoi(f[2]), atoi(f[3]));
		srvunlock(&fs);
	}
	exits(nil);
}
