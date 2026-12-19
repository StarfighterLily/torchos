#include <u.h>
#include <libc.h>
#include "gfx.h"

/*
 * A graphical program's window (lantern(1)): its pixels attached, and its
 * events. A process for each of kbd, mouse and win/wait, sharing this one's
 * memory, reads that file and queues what it says; winevent takes from the
 * queue. The segment is this process's alone: the others never draw.
 */

enum {
	Nev	= 256,
	Nreader	= 3,
	Rkbd	= 0,
	Rmouse,
	Rwait,
};

typedef struct Queue Queue;
struct Queue {
	Lock	l;
	long	sem;		/* events there are */
	Event	ev[Nev];
	uint	r, w;
	int	pid[Nreader];
	int	resize;		/* an Eresize is queued: one is enough */
	int	wake;		/* and an Ewake */
	char	*seg;		/* attached */
	char	name[64];	/* its name */
};

static void
put(Queue *q, Event *e)
{
	Event *last;

	lock(&q->l);
	last = &q->ev[(q->w - 1) % Nev];
	if(e->type == Emouse && q->w != q->r && last->type == Emouse && last->buttons == e->buttons
	&& q->w - q->r >= 2 && q->ev[(q->w - 2) % Nev].type == Emouse && q->ev[(q->w - 2) % Nev].buttons == e->buttons)
		*last = *e;		/* it only moved, again */
	else if(q->w - q->r < Nev && !(e->type == Eresize && q->resize) && !(e->type == Ewake && q->wake)){
		if(e->type == Eresize)
			q->resize = 1;
		if(e->type == Ewake)
			q->wake = 1;
		q->ev[q->w++ % Nev] = *e;
		semrelease(&q->sem, 1);
	}
	unlock(&q->l);
}

static void
readkbd(int fd, Queue *q)
{
	char buf[256], *p, *e;
	Event ev;
	long n;
	int mods;

	mods = 0;
	while((n = read(fd, buf, sizeof buf - 1)) > 0){
		buf[n] = 0;
		for(p = buf; *p != 0; p = e){
			if((e = strchr(p, '\n')) != nil)
				*e++ = 0;
			else
				e = p + strlen(p);
			if(kbdline(p, &mods, &ev))
				put(q, &ev);
		}
	}
}

static void
readmouse(int fd, Queue *q)
{
	char buf[64], *f[6];
	Event ev;
	long n;

	while((n = read(fd, buf, sizeof buf - 1)) > 0){
		buf[n] = 0;
		if(getfields(buf, f, nelem(f), 1, " ") < 5)
			continue;
		memset(&ev, 0, sizeof ev);
		ev.type = Emouse;
		ev.x = atoi(f[1]);
		ev.y = atoi(f[2]);
		ev.buttons = atoi(f[3]);
		ev.msec = strtol(f[4], nil, 10);
		put(q, &ev);
	}
}

static void
readwait(int fd, Queue *q)
{
	char buf[128];
	Event ev;
	long n;

	memset(&ev, 0, sizeof ev);
	while((n = read(fd, buf, sizeof buf - 1)) > 0){
		buf[n] = 0;
		if(strstr(buf, "resize") != nil){
			ev.type = Eresize;
			put(q, &ev);
		}
	}
	ev.type = Egone;
	put(q, &ev);
}

static int
reader(int which, int fd, Queue *q)
{
	int pid;

	if((pid = rfork(RFPROC|RFMEM|RFNOWAIT)) != 0)
		return pid;
	switch(which){
	case Rkbd:
		readkbd(fd, q);
		break;
	case Rmouse:
		readmouse(fd, q);
		break;
	case Rwait:
		readwait(fd, q);
		break;
	}
	exits(nil);
}

/* the pixels there are now: -1 if they can't be had, with w as it was */
static int
attach(Win *w)
{
	char buf[128], *f[4], *seg;
	Queue *q;
	Image *m;
	long n;

	q = w->aux;
	if((n = pread(w->image, buf, sizeof buf - 1, 0)) <= 0)
		return -1;
	buf[n] = 0;
	if(tokenize(buf, f, nelem(f)) != 3){
		werrstr("what /dev/win/image says makes no sense");
		return -1;
	}
	if(strcmp(f[0], q->name) == 0)
		return 0;		/* told twice of one change */
	if((seg = segattach(0, f[0], nil, 0)) == nil)
		return -1;
	if((m = imgof((u32*)seg, atoi(f[1]), atoi(f[2]), atoi(f[1]))) == nil){
		segdetach(seg);
		return -1;
	}
	imgfree(w->img);
	if(q->seg != nil)
		segdetach(q->seg);
	q->seg = seg;
	snprint(q->name, sizeof q->name, "%s", f[0]);
	w->img = m;
	w->w = m->w;
	w->h = m->h;
	return 0;
}

void
winsize(Win *w, int width, int height)
{
	fprint(w->ctl, "size %d %d", width, height);
}

void
winwake(Win *w)
{
	Event ev;

	memset(&ev, 0, sizeof ev);
	ev.type = Ewake;
	put(w->aux, &ev);
}

void
winclose(Win *w)
{
	Queue *q;

	q = w->aux;
	for(int i = 0; i < Nreader; i++)
		if(q->pid[i] > 0)
			postnote(PNPROC, q->pid[i], "kill");
	close(w->ctl);
	close(w->image);
	close(w->kbd);
	close(w->mouse);
	close(w->wait);
	imgfree(w->img);
	if(q->seg != nil)
		segdetach(q->seg);
	free(q);
	free(w);
}

Win*
winopen(char *label, int width, int height)
{
	Queue *q;
	Win *w;

	if((w = mallocz(sizeof *w, 1)) == nil)
		return nil;
	if((q = mallocz(sizeof *q, 1)) == nil){
		free(w);
		return nil;
	}
	w->aux = q;
	w->ctl = open("/dev/win/ctl", ORDWR);
	w->image = open("/dev/win/image", OREAD);
	w->kbd = open("/dev/kbd", OREAD);
	w->mouse = open("/dev/mouse", OREAD);
	w->wait = open("/dev/win/wait", OREAD);
	if(w->ctl < 0 || w->image < 0 || w->kbd < 0 || w->mouse < 0 || w->wait < 0)
		goto fail;
	if(label != nil)
		fprint(w->ctl, "label '%s'", label);
	if(width > 0 && height > 0)
		winsize(w, width, height);
	if(attach(w) < 0)
		goto fail;
	q->pid[Rkbd] = reader(Rkbd, w->kbd, q);
	q->pid[Rmouse] = reader(Rmouse, w->mouse, q);
	q->pid[Rwait] = reader(Rwait, w->wait, q);
	if(q->pid[Rkbd] < 0 || q->pid[Rmouse] < 0 || q->pid[Rwait] < 0)
		goto fail;
	return w;
fail:
	winclose(w);
	return nil;
}

void
winflush(Win *w, Rect r)
{
	r = rectisect(r, imgrect(w->img));
	if(!rectempty(r))
		fprint(w->ctl, "flush %d %d %d %d", r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
}

int
winevent(Win *w, Event *e, long ms)
{
	Queue *q;
	int r;

	q = w->aux;
	while((r = ms < 0 ? semacquire(&q->sem, 1) : tsemacquire(&q->sem, ms)) < 0)
		;			/* a note */
	if(r == 0)
		return 0;
	lock(&q->l);
	*e = q->ev[q->r++ % Nev];
	if(e->type == Eresize)
		q->resize = 0;
	if(e->type == Ewake)
		q->wake = 0;
	unlock(&q->l);
	if(e->type == Eresize && attach(w) < 0)
		e->type = Egone;
	return 1;
}
