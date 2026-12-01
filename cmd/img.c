#include <u.h>
#include <libc.h>
#include <gfx.h>

/*
 * img [file]: a picture, a PNG or Plan 9's uncompressed image, in this
 * window of Lantern's: as it is, or made to fit if it's larger than the
 * window. q, Escape or Delete ends it. -9 instead writes it as a Plan 9
 * image on standard output, and -p as a PNG, which want no window.
 */

enum {
	Maxw	= 800,		/* the window is made to fit the picture, up to this */
	Maxh	= 600,
	Square	= 8,
};

enum {
	Bg	= 0xff221d1a,
	Light	= 0xff8a8a8a,	/* the squares behind what's transparent */
	Dark	= 0xff6a6a6a,
};

static void
usage(void)
{
	fprint(2, "usage: img [-9p] [file]\n");
	exits("usage");
}

static void
draw(Win *w, Image *m)
{
	Image *t;
	Rect r;
	int iw, ih;

	iw = m->w;
	ih = m->h;
	if(iw > w->w){
		ih = (vlong)ih * w->w / iw;
		iw = w->w;
	}
	if(ih > w->h){
		iw = (vlong)iw * w->h / ih;
		ih = w->h;
	}
	if(iw < 1)
		iw = 1;
	if(ih < 1)
		ih = 1;
	r = rectat((w->w - iw)/2, (w->h - ih)/2, iw, ih);
	imgfill(w->img, imgrect(w->img), Bg);
	t = m;
	if(iw != m->w || ih != m->h){
		if((t = imgalloc(iw, ih)) == nil)
			sysfatal("out of memory");
		imgscale(t, imgrect(t), m, imgrect(m));
	}
	if(m->alpha){
		w->img->clip = r;
		for(int y = 0; y < ih; y += Square)
			for(int x = 0; x < iw; x += Square)
				imgfill(w->img, rectat(r.x0 + x, r.y0 + y, Square, Square), (x/Square + y/Square) % 2 ? Light : Dark);
		w->img->clip = imgrect(w->img);
		imgover(w->img, r.x0, r.y0, t, imgrect(t));
	}else
		imgcopy(w->img, r.x0, r.y0, t, imgrect(t));
	if(t != m)
		imgfree(t);
	winflush(w, imgrect(w->img));
}

void
main(int argc, char **argv)
{
	char label[64], *name;
	Image *m;
	Event e;
	Win *w;
	int fd, how;

	how = 0;
	ARGBEGIN{
	case '9':
	case 'p':
		how = ARGC();
		break;
	default:
		usage();
	}ARGEND
	if(argc > 1)
		usage();
	fd = 0;
	name = "standard input";
	if(argc == 1){
		name = argv[0];
		if((fd = open(name, OREAD)) < 0)
			sysfatal("%s: %r", name);
	}
	if((m = imgread(fd)) == nil)
		sysfatal("%s: %r", name);
	if(how != 0){
		if((how == '9' ? imgwrite(1, m) : pngwrite(1, m)) < 0)
			sysfatal("write: %r");
		exits(nil);
	}
	snprint(label, sizeof label, "%s", strrchr(name, '/') != nil ? strrchr(name, '/') + 1 : name);
	if((w = winopen(label, m->w < Maxw ? m->w : Maxw, m->h < Maxh ? m->h : Maxh)) == nil)
		sysfatal("no window: %r");
	draw(w, m);
	while(winevent(w, &e, -1) && e.type != Egone){
		if(e.type == Eresize)
			draw(w, m);
		if(e.type == Ekey && e.down && (e.key == 'q' || e.key == Kesc || e.key == Kdel || e.key == 0x03))
			break;
	}
	winclose(w);
	exits(nil);
}
