#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "virtio.h"

/*
 * virtio-input (Virtual I/O Device Version 1.2, OASIS, 5.8): QEMU's
 * tablet, mouse and keyboard. The device gives events in the form of
 * Linux's input subsystem (5.8.6: type, code, value), whose numbers are in
 * linux/input-event-codes.h. A kernel process takes them and hands them to
 * the pointer (mouse.c) or the keyboard layer (kbd.c): movement and buttons
 * are gathered until the event that says a report is whole (Evsyn).
 */

enum {
	Typeinput = 18,

	/* the configuration (5.8.5): what's written to the first two says what the rest is */
	Cfgsel	= 0,
	Cfgsubsel = 1,
	Cfgsize	= 2,
	Cfgdata	= 8,
	Selabs	= 0x12,		/* an axis (subsel): its least and greatest, 32 bits each, first */

	Evsyn	= 0,
	Evkey	= 1,
	Evrel	= 2,
	Evabs	= 3,

	Relx	= 0,
	Rely	= 1,
	Relwheel = 8,
	Absx	= 0,
	Absy	= 1,

	Btnleft	= 0x110,
	Btnright = 0x111,
	Btnmiddle = 0x112,
	Btngeardown = 0x150,	/* the wheel, as some versions of QEMU's tablet have it */
	Btngearup = 0x151,

	Absmax	= 32767,	/* what an axis is made, for mouseabs */
	Relmax	= 10000,	/* no mouse moves so far in a report */
	Wheelmax = 8,

	Qevent	= 0,
	Nvq	= 2,		/* events; and statuses (a keyboard's lights), which nothing sends yet */
	Qsize	= 64,
	Pollms	= 10,
	Idlems	= 1000,
};

typedef struct Vevent Vevent;
struct Vevent {
	u16	type;
	u16	code;
	u32	value;
};

typedef struct Vinput Vinput;
struct Vinput {
	Vdev	*d;
	Vevent	*ev;		/* Qsize of them, the device's to write */
	char	name[KNAMELEN];
	vlong	min[2], max[2];	/* the absolute axes */
	vlong	pos[2];
	int	dx, dy;
	int	abs, rel, btn;	/* what this report has had in it */
	int	buttons;
};

/* Linux's keys after the ones whose numbers are set 1's own: each as kbd.c counts them */
static uchar morekeys[] = {
	[96] = 0x9c, [97] = 0x9d, [98] = 0xb5, [100] = 0xb8, [102] = 0xc7, [103] = 0xc8, [104] = 0xc9, [105] = 0xcb,
	[106] = 0xcd, [107] = 0xcf, [108] = 0xd0, [109] = 0xd1, [110] = 0xd2, [111] = 0xd3,
	[125] = 0xdb, [126] = 0xdc, [127] = 0xdd,
};

static void
key(Vinput *v, int code, int value)
{
	int b;

	b = 0;
	switch(code){
	case Btnleft:
		b = Bleft;
		break;
	case Btnright:
		b = Bright;
		break;
	case Btnmiddle:
		b = Bmiddle;
		break;
	case Btngearup:
	case Btngeardown:
		if(value)
			mousewheel(code == Btngearup ? 1 : -1);
		return;
	}
	if(b != 0){
		v->buttons = value ? v->buttons | b : v->buttons & ~b;
		v->btn = 1;
	}else if(code > 0 && code <= 0x58)
		kbdkey(code, value != 0);
	else if(code < (int)nelem(morekeys) && morekeys[code] != 0)
		kbdkey(morekeys[code], value != 0);
}

static int
axis(Vinput *v, int i)
{
	if(v->max[i] <= v->min[i])
		return 0;
	return (v->pos[i] - v->min[i]) * Absmax / (v->max[i] - v->min[i]);
}

/* a report is whole. One of buttons alone, from a tablet that has said where it is, is there still */
static void
report(Vinput *v)
{
	if(v->abs)
		mouseabs(axis(v, 0), axis(v, 1), Absmax, v->buttons);
	else if(v->rel || v->btn)
		mousetrack(v->dx, v->dy, v->buttons);
	v->abs = v->rel = v->btn = 0;
	v->dx = v->dy = 0;
}

static void
event(Vinput *v, Vevent *e)
{
	int value, i;

	value = e->value;
	switch(e->type){
	case Evsyn:
		report(v);
		break;
	case Evkey:
		key(v, e->code, value);
		break;
	case Evrel:
		if(e->code == Relwheel)
			mousewheel(value > Wheelmax ? Wheelmax : value < -Wheelmax ? -Wheelmax : value);
		else if((e->code == Relx || e->code == Rely) && value >= -Relmax && value <= Relmax){
			if(e->code == Relx)
				v->dx = value;
			else
				v->dy = value;
			v->rel = 1;
		}
		break;
	case Evabs:
		i = e->code;
		if(i != Absx && i != Absy)
			break;
		v->pos[i] = value < v->min[i] ? v->min[i] : value > v->max[i] ? v->max[i] : value;
		v->abs = 1;
		break;
	}
}

static void
inputproc(void *a)
{
	Vinput *v;
	Vevent e;
	Vq *q;
	u32 len;
	int i, n;

	v = a;
	q = &v->d->vq[Qevent];
	bigunlock();
	for(;;){
		for(n = 0; (i = vqget(q, &len)) >= 0; n++){
			e = v->ev[i];
			vqadd(q, i, PADDR(&v->ev[i]), sizeof v->ev[i], Dwrite);
			if(len >= sizeof e)
				event(v, &e);
		}
		if(n > 0)
			vqkick(q);
		tsleepkeep(&q->r, vqready, q, v->d->intr ? Idlems : Pollms);
	}
}

/* what the device's configuration has under sel and subsel: its size, 0 for nothing */
static int
cfg(Vdev *d, int sel, int subsel)
{
	vdevcfgw8(d, Cfgsel, sel);
	vdevcfgw8(d, Cfgsubsel, subsel);
	return vdevcfg8(d, Cfgsize);
}

void
virtioinputprobe(Pcidev *p)
{
	static int ninput;
	Vinput *v;
	Vdev *d;

	if((d = vdevopen(p, Typeinput)) == nil)
		return;
	v = malloc(sizeof *v);
	if(v == nil || (v->ev = malloc(Qsize * sizeof v->ev[0])) == nil){
		free(v);
		vdevfail(d);
		return;
	}
	v->d = d;
	snprint(v->name, sizeof v->name, "vinput%d", ninput);
	for(int i = 0; i < 2; i++)
		if(cfg(d, Selabs, i) >= 8){
			v->min[i] = (int)vdevcfg32(d, Cfgdata);
			v->max[i] = (int)vdevcfg32(d, Cfgdata + 4);
		}
	cfg(d, 0, 0);
	if(vdevstart(d, 1ULL<<Fversion1, Nvq, Qsize, v->name) < 0){
		print("torch: virtio-input: the device refused to start\n");
		return;			/* v stays: its name may be an interrupt's now */
	}
	for(int i = 0; i < Qsize; i++)
		vqadd(&d->vq[Qevent], i, PADDR(&v->ev[i]), sizeof v->ev[i], Dwrite);
	if(kproc(v->name, inputproc, v) == nil){
		vdevfail(d);
		return;
	}
	vqkick(&d->vq[Qevent]);
	p->driver = v->name;
	ninput++;
	print("torch: virtio-input: %s: %s\n", v->name, v->max[0] > v->min[0] ? "a tablet" : "a keyboard or a mouse");
}
