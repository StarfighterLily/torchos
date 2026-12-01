#include <u.h>
#include <libc.h>
#include <gfx.h>

/*
 * clock [-t seconds]: the time, in this window of Lantern's, as a clock's
 * face (UTC, till there are time zones). -t shows that time, and it
 * doesn't go. q ends it.
 */

enum {
	Bg	= 0xff14110f,
	Face	= 0xff221d1a,
	Mark	= 0xffe8dccb,
	Minor	= 0xff6e5f50,
	Hand	= 0xffe8dccb,
	Second	= 0xffc8641e,
	One	= 10000,
};

/* sines of 0 to 15 sixtieths of a turn */
static int sines[16] = {0, 1045, 2079, 3090, 4067, 5000, 5878, 6691, 7431, 8090, 8660, 9135, 9511, 9781, 9945, 10000};

static int
sine(int i)
{
	i = (i % 60 + 60) % 60;
	if(i <= 15)
		return sines[i];
	if(i <= 30)
		return sines[30 - i];
	return -sine(i - 30);
}

/* the point r from the middle, at part of a turn: i sixtieths, and frac 60ths of one more */
static Point
hand(Point c, int r, int i, int frac)
{
	vlong x, y;

	x = sine(i) + (vlong)(sine(i+1) - sine(i)) * frac / 60;
	y = sine(i+15) + (vlong)(sine(i+16) - sine(i+15)) * frac / 60;
	return (Point){c.x + x * r / One, c.y - y * r / One};
}

static void
draw(Win *w, long t)
{
	Point c;
	Tm *tm;
	int r;

	tm = gmtime(t);
	c = (Point){w->w/2, w->h/2};
	r = (w->w < w->h ? w->w : w->h) / 2 - 6;
	imgfill(w->img, imgrect(w->img), Bg);
	imgellipse(w->img, rectat(c.x - r, c.y - r, 2*r, 2*r), 0, Face);
	for(int i = 0; i < 60; i++)
		imgline(w->img, hand(c, i % 5 ? r * 94/100 : r * 88/100, i, 0), hand(c, r * 97/100, i, 0), i % 5 ? 1 : 3, i % 5 ? Minor : Mark);
	imgline(w->img, c, hand(c, r * 55/100, tm->hour % 12 * 5 + tm->min / 12, tm->min % 12 * 5), 5, Hand);
	imgline(w->img, c, hand(c, r * 80/100, tm->min, tm->sec), 3, Hand);
	imgline(w->img, c, hand(c, r * 85/100, tm->sec, 0), 1, Second);
	imgellipse(w->img, rectat(c.x - 4, c.y - 4, 8, 8), 0, Second);
	winflush(w, imgrect(w->img));
}

void
main(int argc, char **argv)
{
	long shown, still, now;
	Event e;
	Win *w;

	still = -1;
	ARGBEGIN{
	case 't':
		still = strtol(EARGF(exits("usage")), nil, 10);
		break;
	default:
		fprint(2, "usage: clock [-t seconds]\n");
		exits("usage");
	}ARGEND
	USED(argc);
	if((w = winopen("clock", 0, 0)) == nil)
		sysfatal("no window: %r");
	shown = -1;
	for(;;){
		now = still >= 0 ? still : time(nil);
		if(now != shown)
			draw(w, shown = now);
		if(!winevent(w, &e, still >= 0 ? -1 : 1000 - (nsec() / 1000000) % 1000))
			continue;
		if(e.type == Egone || (e.type == Ekey && e.down && (e.key == 'q' || e.key == Kdel || e.key == 0x03)))
			break;
		if(e.type == Eresize)
			shown = -1;
	}
	winclose(w);
	exits(nil);
}
