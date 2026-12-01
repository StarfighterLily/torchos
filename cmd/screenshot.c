#include <u.h>
#include <libc.h>
#include <gfx.h>

/*
 * screenshot [-w window] file.png: what's on the screen, as it lies in
 * /dev/fb, written as a PNG; or only the part of it where a window of
 * Lantern's is. Reading the screen doesn't take it from anyone.
 */

static struct {
	int	w, h, bytes, stride;
	int	s[3], n[3];		/* red, green and blue: where in a pixel, and how wide */
} fb;

static void
usage(void)
{
	fprint(2, "usage: screenshot [-w window] file.png\n");
	exits("usage");
}

static void
readctl(void)
{
	char buf[512], *l[16], *f[8], *p, *q;
	int fd, nl, top, c, n;
	long k;

	if((fd = open("/dev/fbctl", OREAD)) < 0 || (k = read(fd, buf, sizeof buf - 1)) <= 0)
		sysfatal("/dev/fbctl: %r");
	close(fd);
	buf[k] = 0;
	nl = getfields(buf, l, nelem(l), 1, "\n");
	for(int i = 0; i < nl; i++){
		n = tokenize(l[i], f, nelem(f));
		if(n == 5 && strcmp(f[0], "mode") == 0){
			fb.w = atoi(f[1]);
			fb.h = atoi(f[2]);
			fb.bytes = atoi(f[3]) / 8;
			top = atoi(f[3]);
			for(p = f[4]; *p != 0; p = q){
				c = *p;
				n = strtol(p + 1, &q, 10);
				if(n <= 0 || n > top)
					break;
				top -= n;
				for(int j = 0; j < 3; j++)
					if(c == "rgb"[j]){
						fb.s[j] = top;
						fb.n[j] = n;
					}
			}
		}else if(n == 2 && strcmp(f[0], "stride") == 0)
			fb.stride = atoi(f[1]);
	}
	if(fb.w <= 0 || fb.h <= 0 || fb.bytes < 1 || fb.bytes > 4 || fb.stride < fb.w * fb.bytes || fb.n[0] == 0 || fb.n[1] == 0 || fb.n[2] == 0)
		sysfatal("no screen");
}

static u32
pixel(uchar *p)
{
	u32 v, c, out;

	v = 0;
	for(int i = 0; i < fb.bytes; i++)
		v |= (u32)p[i] << 8*i;
	out = 0xff;
	for(int j = 0; j < 3; j++){
		c = v >> fb.s[j] & ((1 << fb.n[j]) - 1);
		out = out << 8 | c * 255 / ((1 << fb.n[j]) - 1);
	}
	return out;
}

/* where window n is, frame and all */
static Rect
winrect(char *n)
{
	char buf[512], *l[16], *f[8];
	int fd, nl, nf, x, y, w, h;
	long k;

	snprint(buf, sizeof buf, "/n/lantern/%s/ctl", n);
	if((fd = open(buf, OREAD)) < 0 || (k = read(fd, buf, sizeof buf - 1)) <= 0)
		sysfatal("window %s: %r", n);
	close(fd);
	buf[k] = 0;
	nl = getfields(buf, l, nelem(l), 1, "\n");
	x = y = w = h = 0;
	for(int i = 0; i < nl; i++){
		nf = tokenize(l[i], f, nelem(f));
		if(nf == 3 && strcmp(f[0], "size") == 0){
			w = atoi(f[1]);
			h = atoi(f[2]);
		}else if(nf == 3 && strcmp(f[0], "move") == 0){
			x = atoi(f[1]);
			y = atoi(f[2]);
		}
	}
	return rectat(x, y, w + 2*4, h + 2*4 + 22);	/* Lantern's frame */
}

void
main(int argc, char **argv)
{
	char *win;
	uchar *row;
	Image *m;
	Rect r;
	long n, k;
	int fd, out;

	win = nil;
	ARGBEGIN{
	case 'w':
		win = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	if(argc != 1)
		usage();
	readctl();
	r = rect(0, 0, fb.w, fb.h);
	if(win != nil)
		r = rectisect(r, winrect(win));
	if(rectempty(r))
		sysfatal("window %s isn't on the screen", win);
	if((m = imgalloc(r.x1 - r.x0, r.y1 - r.y0)) == nil || (row = malloc(fb.stride)) == nil)
		sysfatal("out of memory");
	if((fd = open("/dev/fb", OREAD)) < 0)
		sysfatal("/dev/fb: %r");
	for(int y = r.y0; y < r.y1; y++){
		for(n = 0; n < fb.w * fb.bytes; n += k)
			if((k = pread(fd, row + n, fb.w * fb.bytes - n, (vlong)y * fb.stride + n)) <= 0)
				sysfatal("/dev/fb: %r");
		for(int x = r.x0; x < r.x1; x++)
			m->pix[(y - r.y0) * m->stride + x - r.x0] = pixel(row + x * fb.bytes);
	}
	if((out = create(argv[0], OWRITE, 0666)) < 0)
		sysfatal("%s: %r", argv[0]);
	if(pngwrite(out, m) < 0)
		sysfatal("%s: %r", argv[0]);
	exits(nil);
}
