/*
 * usbtest: what USB devices say of themselves, taken apart on the host
 * (docs/build.md, "Parser fuzzing"): the kernel's descriptors (kernel/port/
 * usb/desc.c), libusb's HID report descriptors and NCM blocks, built with ASan and
 * UBSan.
 *
 *	usbtest seed rounds
 *
 * Real ones, and ones made at random, must come apart into what was put in
 * them. Then they're damaged, each in a piece of memory just its size:
 * nothing may be read outside it, what comes out must be within what was
 * given, and there must be an end to it. Exits 1 at the first difference.
 */
#include <u.h>
#include <libc.h>
#include <usb.h>

enum {
	Max	= 4096,
};

static u64 rnd;
static u64 theseed;
static long theround;

static u32
below(u32 n)
{
	rnd ^= rnd << 13;
	rnd ^= rnd >> 7;
	rnd ^= rnd << 17;
	return n == 0 ? 0 : (u32)(rnd >> 11) % n;
}

static void
bad(char *why)
{
	printf("usbtest: seed %llu round %ld: %s\n", theseed, theround, why);
	exit(1);
}

/* a copy just its size, damaged; *n may be less after */
static uchar*
damaged(uchar *p, int *n)
{
	uchar *c;
	int i;

	if(*n > 0 && below(3) == 0)
		*n = below(*n);
	c = malloc(*n == 0 ? 1 : *n);
	memmove(c, p, *n);
	if(*n > 0)
		for(i = below(8); i > 0; i--)
			c[below(*n)] = below(4) == 0 ? "\0\1\377\2\11\4\5\200"[below(8)] : below(256);
	return c;
}

/* configurations of random interfaces and endpoints, and what they are */
typedef struct Want Want;
struct Want {
	Uifdesc f;
	Uepdesc e[4];
	int	nep;
};

static int
mkconf(uchar *b, int value, Want *w, int *nw)
{
	uchar *p;
	int i, j, k;

	p = b + Dconflen;
	*nw = 1 + below(5);
	for(i = 0; i < *nw; i++, w++){
		memset(w, 0, sizeof *w);
		w->f.no = below(4);
		w->f.alt = below(3);
		w->f.class = below(256);
		w->f.sub = below(256);
		w->f.proto = below(256);
		w->nep = below(5);
		k = Diflen + (below(4) == 0);
		memset(p, 0, k);
		p[0] = k;
		p[1] = Dinterface;
		p[2] = w->f.no;
		p[3] = w->f.alt;
		p[4] = below(256);
		p[5] = w->f.class;
		p[6] = w->f.sub;
		p[7] = w->f.proto;
		p += k;
		for(j = 0; j < w->nep; j++){
			if(below(3) == 0){
				k = 2 + below(10);	/* a class's own */
				memset(p, 0x55, k);
				p[0] = k;
				p[1] = Dcsinterface;
				p += k;
			}
			w->e[j].addr = 1 + below(15);
			w->e[j].in = below(2);
			w->e[j].type = below(4);
			w->e[j].mps = 1 + below(1024);
			w->e[j].mult = below(3);
			w->e[j].interval = below(256);
			p[0] = Deplen;
			p[1] = Dendpoint;
			p[2] = w->e[j].addr | w->e[j].in<<7;
			p[3] = w->e[j].type;
			p[4] = w->e[j].mps;
			p[5] = w->e[j].mps>>8 | w->e[j].mult<<3;
			p[6] = w->e[j].interval;
			p += Deplen;
			if(below(3) == 0){
				w->e[j].burst = below(16);
				w->e[j].esit = below(65536);
				p[0] = 6;
				p[1] = Dsscompanion;
				p[2] = w->e[j].burst;
				p[3] = 0;
				p[4] = w->e[j].esit;
				p[5] = w->e[j].esit>>8;
				p += 6;
			}
		}
	}
	memset(b, 0, Dconflen);
	b[0] = Dconflen;
	b[1] = Dconfig;
	b[2] = p - b;
	b[3] = (p - b)>>8;
	b[5] = value;
	return p - b;
}

static void
checkconf(const uchar *c, int n, Want *w, int nw)
{
	Uifdesc f;
	Uepdesc e;
	int i, j;

	for(i = 0; i < nw; i++, w++){
		if(usbiface(c, n, i, &f) < 0 || f.no != w->f.no || f.alt != w->f.alt || f.class != w->f.class || f.sub != w->f.sub || f.proto != w->f.proto)
			bad("an interface isn't what it was");
		for(j = 0; j < w->nep; j++)
			if(usbendpt(&f, j, &e) < 0 || memcmp(&e, &w->e[j], sizeof e) != 0)
				bad("an endpoint isn't what it was");
		if(usbendpt(&f, j, &e) == 0)
			bad("an endpoint too many");
	}
	if(usbiface(c, n, i, &f) == 0)
		bad("an interface too many");
}

static void
descs(void)
{
	static uchar b[2*Max];
	Want w[2][8];
	const uchar *c, *cend;
	uchar *d;
	Uifdesc f;
	Uepdesc e;
	int nw[2], n0, n, i, j, k;

	n0 = mkconf(b, 1, w[0], &nw[0]);
	n = n0 + mkconf(b + n0, 2, w[1], &nw[1]);
	for(i = 0; i < 2; i++){
		if((k = usbfindconf(b, n, i+1, &c)) < 0 || c != b + (i == 0 ? 0 : n0))
			bad("a configuration isn't where it was");
		checkconf(c, k, w[i], nw[i]);
	}
	if(usbfindconf(b, n, 3, &c) >= 0 || usbfindconf(b, n, -1, &c) != n0)
		bad("the wrong configuration");
	d = damaged(b, &n);
	for(i = -1; i < 4; i++){
		if((k = usbfindconf(d, n, i, &c)) < 0)
			continue;
		if(c < d || k < Dconflen || k > n - (c - d))
			bad("a configuration outside what was given");
		cend = c + k;
		for(j = 0; usbiface(c, k, j, &f) == 0; j++){
			if(j > Max || f.p < c || f.e > cend || f.p >= f.e)
				bad("an interface outside its configuration");
			for(int l = 0; usbendpt(&f, l, &e) == 0; l++)
				if(l > Max || e.addr < 1 || e.addr > 15 || e.mps < 1 || e.mps > 2047)
					bad("an endpoint that makes no sense");
		}
	}
	/* and as one configuration, whatever it says its length is */
	for(j = 0; usbiface(d, n, j, &f) == 0; j++)
		for(int l = 0; usbendpt(&f, l, &e) == 0; l++)
			if(l > Max)
				bad("no end");
	free(d);
}

/* the boot mouse's and keyboard's report descriptors (HID 1.11, appendix E.10 and E.6), and a tablet's with ids, wheel and 12-bit axes */
static uchar rmouse[] = {
	0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,
	0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81,
	0x25, 0x7f, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xc0, 0xc0,
};
static uchar rkbd[] = {
	0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08,
	0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,
	0x95, 0x01, 0x75, 0x03, 0x91, 0x01, 0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65,
	0x81, 0x00, 0xc0,
};
static uchar rtablet[] = {
	0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, 0x01, 0x05, 0x07, 0x75, 0x08, 0x95, 0x04, 0x15, 0x00, 0x25, 0x65, 0x19, 0x00,
	0x29, 0x65, 0x81, 0x00, 0xc0,
	0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x85, 0x02, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00,
	0x25, 0x01, 0x95, 0x05, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x03, 0x81, 0x03, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
	0x16, 0x00, 0x00, 0x26, 0xff, 0x0f, 0x75, 0x0c, 0x95, 0x02, 0xa4, 0x81, 0x02, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08,
	0x95, 0x01, 0x81, 0x06, 0xb4, 0xc0, 0xc0,
};

static int
value(Hid *h, int app, int page, int usage, uchar *r, int n)
{
	Hidfield *f;
	int v;

	if((f = hidfind(h, app, page, usage)) == nil)
		bad("a field that was there isn't");
	if(!hidvalue(h, f, r, n, &v))
		bad("a value that was there isn't");
	return v;
}

static void
hidknown(void)
{
	static Hid h;
	uchar r[8];
	int x, y, w, v;
	Hidfield *f;

	x = (int)below(255) - 127;
	y = (int)below(255) - 127;
	v = below(8);
	r[0] = v | below(32)<<3;
	r[1] = x;
	r[2] = y;
	if(hidparse(rmouse, sizeof rmouse, &h) < 0 || h.ids)
		bad("the mouse");
	if(value(&h, Umouse, Pgdesktop, Ux, r, 3) != x || value(&h, Umouse, Pgdesktop, Uy, r, 3) != y)
		bad("the mouse's movement");
	for(int i = 0; i < 3; i++)
		if(value(&h, Umouse, Pgbutton, i+1, r, 3) != (v>>i & 1))
			bad("the mouse's buttons");
	if(!(hidfind(&h, Umouse, Pgdesktop, Ux)->flags & Hrelative) || hidvalue(&h, hidfind(&h, Umouse, Pgdesktop, Uy), r, 2, &v))
		bad("the mouse's axes");

	if(hidparse(rkbd, sizeof rkbd, &h) < 0 || h.ids || h.n != 8 + 6)
		bad("the keyboard");
	f = hidfind(&h, Ukeyboard, Pgkeys, 224);
	if(f == nil || f->bit != 0 || f->size != 1 || h.f[8].bit != 16 || h.f[8].size != 8 || (h.f[8].flags & Hvariable))
		bad("the keyboard's keys");

	if(hidparse(rtablet, sizeof rtablet, &h) < 0 || !h.ids)
		bad("the tablet");
	x = below(4096);
	y = below(4096);
	w = (int)below(255) - 127;
	v = below(32);
	r[0] = 2;
	r[1] = v;
	r[2] = x;
	r[3] = x>>8 | y<<4;
	r[4] = y>>4;
	r[5] = w;
	if(value(&h, Umouse, Pgdesktop, Ux, r, 6) != x || value(&h, Umouse, Pgdesktop, Uy, r, 6) != y || value(&h, -1, Pgdesktop, Uwheel, r, 6) != w)
		bad("the tablet's place");
	if(value(&h, Umouse, Pgbutton, 5, r, 6) != v>>4)
		bad("the tablet's buttons");
	r[0] = 1;
	if(hidvalue(&h, hidfind(&h, Umouse, Pgdesktop, Ux), r, 6, &v))
		bad("another report's value");
}

static void
hiddamaged(void)
{
	static struct { uchar *p; int n; } all[] = {{rmouse, sizeof rmouse}, {rkbd, sizeof rkbd}, {rtablet, sizeof rtablet}};
	static Hid h;
	uchar big[Max], *d, *r;
	int i, k, n, rn, v;

	/* several, one after another, so that there are many fields */
	n = 0;
	for(k = 1 + below(6); k > 0; k--){
		i = below(nelem(all));
		memmove(big + n, all[i].p, all[i].n);
		n += all[i].n;
	}
	d = damaged(big, &n);
	if(hidparse(d, n, &h) == 0){
		if(h.n < 1 || h.n > Maxhidfield)
			bad("fields");
		rn = below(64);
		r = malloc(rn == 0 ? 1 : rn);
		for(i = 0; i < rn; i++)
			r[i] = below(256);
		for(i = 0; i < h.n; i++)
			if(h.f[i].size < 1 || h.f[i].size > 32)
				bad("a field's size");
			else
				hidvalue(&h, &h.f[i], r, rn, &v);
		free(r);
	}
	free(d);
}

typedef struct Got Got;
struct Got {
	const uchar *b;
	int	n;
	int	nf;
	int	len;
	uchar	sum;
};

static void
got(void *a, const uchar *p, int n)
{
	Got *g;

	g = a;
	if(n < 0 || p < g->b || p + n > g->b + g->n)
		bad("a frame outside its block");
	g->nf++;
	g->len += n;
	for(int i = 0; i < n; i++)
		g->sum += p[i];
}

static void
ncm(void)
{
	static uchar b[Max + Ncmhdr], frame[Max];
	uchar *d, sum;
	int n, len, div, rem;
	Got g;

	len = 1 + below(1514);
	sum = 0;
	for(int i = 0; i < len; i++)
		sum += frame[i] = below(256);
	div = 1<<below(9);
	rem = below(div);
	n = ncmpack(b, below(65536), frame, len, div, rem);
	if(n > len + Ncmhdr)
		bad("a block longer than it may be");
	g = (Got){.b = b, .n = n};
	if(ncmunpack(b, n, got, &g) != 1 || g.nf != 1 || g.len != len || g.sum != sum)
		bad("a block's frame isn't what it was");
	if((b[20] | b[21]<<8) % div != rem)
		bad("a frame isn't where it was asked to be");
	d = damaged(b, &n);
	g = (Got){.b = d, .n = n};
	ncmunpack(d, n, got, &g);
	free(d);
}

int
main(int argc, char *argv[])
{
	long rounds;

	if(argc != 3){
		printf("usage: usbtest seed rounds\n");
		return 2;
	}
	theseed = strtoull(argv[1], nil, 0);
	rounds = strtol(argv[2], nil, 0);
	rnd = theseed * 0x9e3779b97f4a7c15ULL + 1;
	for(theround = 0; theround < rounds; theround++){
		descs();
		hidknown();
		hiddamaged();
		ncm();
	}
	printf("%ld rounds\n", rounds);
	return 0;
}
