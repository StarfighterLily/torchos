#include <u.h>
#include <libc.h>
#include "usb.h"

/*
 * HID report descriptors (Device Class Definition for Human Interface
 * Devices 1.11, 6.2.2): a program of short items, which sets up a state
 * and, at each Input, says what comes next in the report. The state
 * is global items, kept (and pushed and popped), and local ones, the usages
 * chiefly, which go after each main item.
 */

enum {
	/* an item's type and tag (6.2.2.3): the prefix without its size */
	Minput	= 0x80,
	Moutput	= 0x90,
	Mfeature = 0xb0,
	Mcollection = 0xa0,
	Mend	= 0xc0,
	Gpage	= 0x04,
	Gmin	= 0x14,
	Gmax	= 0x24,
	Gsize	= 0x74,
	Gid	= 0x84,
	Gcount	= 0x94,
	Gpush	= 0xa4,
	Gpop	= 0xb4,
	Lusage	= 0x08,
	Lmin	= 0x18,
	Lmax	= 0x28,
	Long	= 0xfe,

	Nusage	= 64,
	Nstack	= 8,
	Maxbits	= 64*8*8,	/* in a report: more is nonsense */
};

typedef struct Global Global;
struct Global {
	int	page;
	s32	min, max;
	u32	size, count;
	int	id;
};

typedef struct Parse Parse;
struct Parse {
	Global	g;
	Global	stack[Nstack];
	int	nstack;
	u32	usage[Nusage];	/* the page above */
	int	nusage;
	u32	umin, umax;
	int	range;		/* there's a umin and a umax */
	int	depth;
	int	app;
	u16	bit[256];	/* how far each report has got */
};

static s32
item(const uchar *p, int n, int sign)
{
	u32 v;

	v = 0;
	for(int i = 0; i < n; i++)
		v |= (u32)p[i]<<8*i;
	if(sign && n > 0 && n < 4 && (p[n-1] & 0x80))
		v |= ~0U<<8*n;
	return v;
}

/* the i'th value's usage: those named, the last of them again for the rest; or from the range */
static u32
usage(Parse *s, u32 i)
{
	if(s->nusage > 0)
		return s->usage[i < (u32)s->nusage ? i : (u32)s->nusage - 1];
	if(s->range)
		return s->umin + (i < s->umax - s->umin ? i : s->umax - s->umin);
	return 0;
}

static int
input(Parse *s, Hid *h, int flags)
{
	Hidfield *f;
	u32 u, i;

	if(s->g.size > 32 || s->g.count > Maxbits || s->bit[s->g.id] + s->g.size*s->g.count > Maxbits)
		return -1;
	if(!(flags & Hconst) && s->g.size > 0)
		for(i = 0; i < s->g.count && h->n < Maxhidfield; i++){
			f = &h->f[h->n++];
			u = usage(s, i);
			f->id = s->g.id;
			f->flags = flags;
			f->size = s->g.size;
			f->bit = s->bit[s->g.id] + i*s->g.size;
			f->page = u>>16;
			f->usage = u;
			f->app = s->app;
			f->min = s->g.min;
			f->max = s->g.max;
		}
	s->bit[s->g.id] += s->g.size * s->g.count;
	return 0;
}

static u32
full(Parse *s, u32 v, int n)
{
	return n == 4 ? v : (u32)s->g.page<<16 | (v & 0xffff);
}

int
hidparse(const uchar *p, int n, Hid *h)
{
	const uchar *e;
	Parse *s;
	u32 v;
	int k, tag, bad;

	memset(h, 0, sizeof *h);
	if((s = mallocz(sizeof *s, 1)) == nil)
		return -1;
	bad = 0;
	for(e = p + n; p < e && !bad; p += k){
		if(*p == Long){
			k = e - p > 2 ? 3 + p[1] : 1;
			if(k > e - p)
				bad = 1;
			continue;
		}
		tag = *p & 0xfc;
		k = *p & 3;
		if(k == 3)
			k = 4;
		p++;
		if(k > e - p){
			bad = 1;
			break;
		}
		v = item(p, k, 0);
		switch(tag){
		case Gpage:
			s->g.page = v & 0xffff;
			break;
		case Gmin:
			s->g.min = item(p, k, 1);
			break;
		case Gmax:
			/* some say 255 for a maximum in one byte, meaning it */
			s->g.max = item(p, k, s->g.min < 0);
			break;
		case Gsize:
			s->g.size = v;
			break;
		case Gcount:
			s->g.count = v;
			break;
		case Gid:
			if(v == 0 || v > 255)
				bad = 1;
			else{
				s->g.id = v;
				h->ids = 1;
			}
			break;
		case Gpush:
			if(s->nstack == Nstack)
				bad = 1;
			else
				s->stack[s->nstack++] = s->g;
			break;
		case Gpop:
			if(s->nstack == 0)
				bad = 1;
			else
				s->g = s->stack[--s->nstack];
			break;
		case Lusage:
			if(s->nusage < Nusage)
				s->usage[s->nusage++] = full(s, v, k);
			break;
		case Lmin:
			s->umin = full(s, v, k);
			s->range |= 1;
			break;
		case Lmax:
			s->umax = full(s, v, k);
			s->range |= 2;
			break;
		case Mcollection:
			if(s->depth++ == 0){
				v = usage(s, 0);
				s->app = v>>16 == Pgdesktop ? (int)(v & 0xffff) : 0;
			}
			break;
		case Mend:
			if(s->depth-- == 0)
				bad = 1;
			break;
		case Minput:
			s->range = s->range == 3 && s->umax >= s->umin;
			bad |= input(s, h, v) < 0;
			break;
		}
		if((tag & 0x0c) == 0){		/* a main item: the local ones have been used */
			s->nusage = 0;
			s->range = 0;
		}
	}
	free(s);
	return bad || h->n == 0 ? -1 : 0;
}

int
hidvalue(Hid *h, Hidfield *f, const uchar *r, int n, int *v)
{
	u32 x;
	int i, b;

	if(h->ids){
		if(n < 1 || r[0] != f->id)
			return 0;
		r++;
		n--;
	}
	if(f->bit + f->size > 8*n)
		return 0;
	x = 0;
	for(i = 0; i < f->size; i++){
		b = f->bit + i;
		x |= (u32)(r[b/8]>>b%8 & 1)<<i;
	}
	if(f->min < 0 && f->size < 32 && (x>>(f->size - 1) & 1))
		x |= ~0U<<f->size;
	*v = x;
	return 1;
}

Hidfield*
hidfind(Hid *h, int app, int page, int usage)
{
	for(int i = 0; i < h->n; i++)
		if((app < 0 || h->f[i].app == app) && h->f[i].page == page && h->f[i].usage == usage && (h->f[i].flags & Hvariable))
			return &h->f[i];
	return nil;
}
