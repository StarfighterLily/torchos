#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "io.h"

/*
 * AC'97 (Audio Codec '97, Revision 2.3, Intel; and the controller in Intel's
 * I/O controller hubs, the 82801AA's datasheet and its successors'): QEMU's
 * and VirtualBox's AC97, older laptops. A PC's: its registers are I/O ports.
 * Only controllers known to be laid out as Intel's are taken: SiS's 7012 has
 * two registers swapped and counts in bytes, and VIA's are another thing.
 *
 * The controller's first window is the codec's mixer, 16-bit registers that
 * are the codec's own; the second its bus masters, of which PCM out plays
 * buffers from a list of 32. The list here is the ring four times over, a
 * fragment a buffer, and the last valid one is kept just behind the one
 * playing, so it never reaches it and plays round and round.
 */

enum {
	/* the mixer (AC'97 2.3, 5.7) */
	Reset	= 0x00,		/* written, the codec's registers are reset; read, what it has */
	Master	= 0x02,
	Hpvol	= 0x04,
	Pcmvol	= 0x18,
	Powerdown = 0x26,
	Extid	= 0x28,
	Extctl	= 0x2a,
	Frontrate = 0x2c,
	Vendor1	= 0x7c,
	Vendor2	= 0x7e,

	Hpout	= 1<<4,		/* Reset: it has a headphone out */
	Mute	= 1<<15,
	Zerodb	= 0x0808,	/* Pcmvol: no gain, both channels */
	Pwready	= 0xe,		/* Powerdown: DAC, analog and reference ready */
	Eapd	= 1<<15,	/* Powerdown: the external amplifier off */
	Vra	= 1<<0,		/* Extid, Extctl: variable rates */

	/* the bus masters (82801AA, 13.1.2): PCM out's */
	Pobdbar	= 0x10,
	Pociv	= 0x14,
	Polvi	= 0x15,
	Posr	= 0x16,
	Popicb	= 0x18,		/* samples left in the buffer it's in */
	Pocr	= 0x1b,
	Picr	= 0x0b,		/* and PCM in's and the microphone's controls, to quiet them */
	Mccr	= 0x2b,
	Globcnt	= 0x2c,
	Globsta	= 0x30,
	Cas	= 0x34,		/* reading it says whether the codec is busy, and makes it so */

	/* a box's status */
	Dch	= 1<<0,		/* halted */
	Lvbci	= 1<<2,
	Bcis	= 1<<3,
	Fifoe	= 1<<4,

	/* a box's control */
	Rpbm	= 1<<0,		/* run */
	Rr	= 1<<1,		/* reset its registers */
	Ioce	= 1<<4,

	Gie	= 1<<0,		/* Globcnt: the codec's GPI interrupt */
	Cold	= 1<<1,		/* out of cold reset */
	Warm	= 1<<2,
	Linkoff	= 1<<3,
	Pcmmode	= 0xf<<20,	/* 4 and 6 channels, 20 bits (ICH4 on): 0 is 16-bit stereo */
	Pcr	= 1<<8,		/* Globsta: the primary codec is ready */

	Ioc	= 1<<15,	/* a buffer's control: interrupt when it's played */

	Nbuf	= 32,
	Nfrag	= 8,
	Frag	= 4096,
	Tail	= 3,		/* its position is what it has fetched: QEMU's buffer is ahead of what's heard */
	Readyms	= 1000,
	Dmams	= 10,
	Casus	= 100,
	Maxrate	= 48000,	/* above it a codec needs a double rate, not used */
	Ccmulti	= 0x04,		/* PCI class: multimedia, subclass audio */
	Ccsubaudio = 0x01,
	Namlen	= 0x80,
	Nabmlen	= 0x40,
};

typedef struct Bd Bd;
struct Bd {
	u32	addr;
	u16	len;		/* samples, of 16 bits */
	u16	ctl;
};

typedef struct Ac97 Ac97;
struct Ac97 {
	Audio	audio;
	Pcidev	*pci;
	u16	nam;
	u16	nabm;
	Page	*pg;		/* the list */
	Page	*ringpg;
	Bd	*bdl;
	int	vra;
	u16	regs[2];	/* each output's volume register */
	int	maxatt[2];	/* and its steps: 31 or 63 */
	int	out;
	int	vol;
};

static char *outnames[] = {"line", "headphone"};

/* the controllers laid out as Intel's: the ICHs' (ICH to ICH7, the ESBs, the 440MX), NVIDIA's nForces, AMD's 768 and 8111 */
static struct {
	u16	vid, did;
} ids[] = {
	{0x8086, 0x2415}, {0x8086, 0x2425}, {0x8086, 0x2445}, {0x8086, 0x2485}, {0x8086, 0x24c5}, {0x8086, 0x24d5},
	{0x8086, 0x25a6}, {0x8086, 0x266e}, {0x8086, 0x27de}, {0x8086, 0x2698}, {0x8086, 0x7195},
	{0x10de, 0x01b1}, {0x10de, 0x003a}, {0x10de, 0x006a}, {0x10de, 0x0059}, {0x10de, 0x008a}, {0x10de, 0x00da},
	{0x10de, 0x00ea}, {0x10de, 0x026b},
	{0x1022, 0x7445}, {0x1022, 0x746d},
};

static int
known(Pcidev *p)
{
	usize i;

	for(i = 0; i < nelem(ids); i++)
		if(p->vid == ids[i].vid && p->did == ids[i].did)
			return 1;
	return 0;
}

/* the codec isn't busy: a while, and then gone on with as if it weren't */
static void
cas(Ac97 *c)
{
	u64 t;

	for(t = archns(); inb(c->nabm + Cas) & 1; )
		if(archns() - t > Casus*1000)
			break;
}

static u16
rmix(Ac97 *c, int r)
{
	cas(c);
	return inw(c->nam + r);
}

static void
wmix(Ac97 *c, int r, u16 v)
{
	cas(c);
	outw(c->nam + r, v);
}

/* a box (its control register cr; its status is 5 before) stopped, and its registers reset */
static void
halt(Ac97 *c, int cr)
{
	u64 t;

	outb(c->nabm + cr, 0);
	for(t = archns(); (inw(c->nabm + cr - 5) & Dch) == 0 && archns() - t < Dmams*1000000ULL; )
		archpause();
	outb(c->nabm + cr, Rr);
	for(t = archns(); (inb(c->nabm + cr) & Rr) && archns() - t < Dmams*1000000ULL; )
		archpause();
}

static int
start(Audio *a, int rate)
{
	Ac97 *c;
	int i;

	c = a->ctlr;
	if(c->vra){
		wmix(c, Frontrate, rate);
		if(rmix(c, Frontrate) != rate)
			return -1;
	}else if(rate != Maxrate)
		return -1;
	halt(c, Pocr);
	for(i = 0; i < Nbuf; i++){
		c->bdl[i].addr = PADDR(a->ring + (i % Nfrag)*Frag);
		c->bdl[i].len = Frag/2;
		c->bdl[i].ctl = Ioc;
	}
	coherence();
	outl(c->nabm + Pobdbar, PADDR(c->bdl));
	outb(c->nabm + Polvi, Nbuf-1);
	outw(c->nabm + Posr, Lvbci|Bcis|Fifoe);
	outb(c->nabm + Pocr, Ioce|Rpbm);
	return 0;
}

static void
stop(Audio *a)
{
	halt(a->ctlr, Pocr);
}

/* the buffer it's in, and how far, with the last valid one moved on to just behind it */
static usize
pos(Audio *a)
{
	Ac97 *c;
	int civ, i;
	usize left;

	c = a->ctlr;
	civ = 0;
	left = 0;
	for(i = 0; i < 3; i++){
		civ = inb(c->nabm + Pociv) & (Nbuf-1);
		left = inw(c->nabm + Popicb) * 2;
		if(left != 0 && (inb(c->nabm + Pociv) & (Nbuf-1)) == civ)
			break;		/* not read across the end of a buffer */
	}
	outb(c->nabm + Polvi, (civ + Nbuf-1) & (Nbuf-1));
	/*
	 * Nothing left is a buffer's length not yet loaded as the index moves on
	 * (ICH's, for a moment): taken as the buffer's start, behind rather than
	 * ahead, so what's being fetched isn't cleared.
	 */
	if(left == 0 || left > Frag)
		left = Frag;
	return ((civ % Nfrag)*Frag + Frag - left) % (Nfrag*Frag);
}

static void
intr(Ureg *u, void *arg)
{
	Ac97 *c;
	u16 s;

	USED(u);
	c = arg;
	s = inw(c->nabm + Posr);
	if((s & (Lvbci|Bcis|Fifoe)) == 0)
		return;
	outw(c->nabm + Posr, s & (Lvbci|Bcis|Fifoe));	/* written back, they're cleared */
	audiointr(&c->audio);
}

/* the chosen output's attenuation: pct of the way from its most to none; 0 mutes it */
static char*
setvolume(Audio *a, int pct)
{
	Ac97 *c;
	u16 att;

	c = a->ctlr;
	c->vol = pct;
	if(pct == 0)
		wmix(c, c->regs[c->out], Mute);
	else{
		att = (100 - pct) * c->maxatt[c->out] / 100;
		wmix(c, c->regs[c->out], att<<8 | att);
	}
	return nil;
}

/* the other output muted, and the volume on this one */
static char*
setout(Audio *a, int i)
{
	Ac97 *c;
	int j;

	c = a->ctlr;
	for(j = 0; j < Maxaudioouts && a->outs[j] != nil; j++)
		if(j != i)
			wmix(c, c->regs[j], Mute);
	c->out = i;
	return setvolume(a, c->vol);
}

/* an output's attenuation steps: 6 bits' if the sixth sticks, as a codec with 5 makes it all ones instead */
static int
steps(Ac97 *c, int r)
{
	wmix(c, r, Mute|0x2020);
	return (rmix(c, r) & 0x3f3f) == 0x2020 ? 63 : 31;
}

/* the codec out of reset and ready; -1 if it never is */
static int
reset(Ac97 *c)
{
	u32 cnt;
	u64 t;

	/* what firmware or another system left (more channels, the link off, an interrupt nothing here clears) undone */
	cnt = inl(c->nabm + Globcnt) & ~(Gie|Linkoff|Pcmmode);
	if((cnt & Cold) == 0)
		outl(c->nabm + Globcnt, cnt | Cold);
	else{
		outl(c->nabm + Globcnt, cnt | Warm);
		for(t = archns(); inl(c->nabm + Globcnt) & Warm; )
			if(archns() - t > Dmams*1000000ULL)
				break;
	}
	for(t = archns(); (inl(c->nabm + Globsta) & Pcr) == 0; )
		if(archns() - t > Readyms*1000000ULL)
			return -1;
	wmix(c, Reset, 0);
	for(t = archns(); (rmix(c, Powerdown) & Pwready) != Pwready; )
		if(archns() - t > Readyms*1000000ULL)
			return -1;
	return 0;
}

/* the rates the codec has: with variable rates, those it takes as they're asked */
static u32
rates(Ac97 *c)
{
	u32 r;
	int i;

	if((rmix(c, Extid) & Vra) == 0){
		for(i = 0; audiorates[i] != Maxrate; i++)
			;
		return 1<<i;
	}
	wmix(c, Extctl, rmix(c, Extctl) | Vra);
	c->vra = 1;
	r = 0;
	for(i = 0; i < Naudiorates && audiorates[i] <= Maxrate; i++){
		wmix(c, Frontrate, audiorates[i]);
		if(rmix(c, Frontrate) == audiorates[i])
			r |= 1<<i;
	}
	wmix(c, Frontrate, Maxrate);
	return r;
}

static void
giveup(Ac97 *c, char *why)
{
	print("torch: ac97 %d.%d.%d: %s\n", c->pci->bdf >> 8, (c->pci->bdf >> 3) & 31, c->pci->bdf & 7, why);
	halt(c, Pocr);
	pcimaster(c->pci, 0);
	if(c->pg != nil)
		pagefree(c->pg);
	if(c->ringpg != nil)
		pagefree(c->ringpg);
	free(c);
}

void
ac97probe(Pcidev *p)
{
	static char name[] = "ac97";
	Ac97 *c;
	int n;

	if(p->ccrb != Ccmulti || p->ccru != Ccsubaudio)
		return;
	if(!known(p))
		return;
	if(!p->mem[0].io || p->mem[0].size < Namlen || !p->mem[1].io || p->mem[1].size < Nabmlen ||
	   p->mem[0].bar == 0 || p->mem[1].bar == 0)
		return;		/* its I/O windows off (an ICH4's may be): its memory ones aren't used */
	c = malloc(sizeof *c);
	if(c == nil)
		return;
	c->pci = p;
	c->nam = p->mem[0].bar;
	c->nabm = p->mem[1].bar;
	pcienable(p);
	halt(c, Picr);
	halt(c, Mccr);
	halt(c, Pocr);
	c->pg = pagealloclow(0, Okernel);
	c->ringpg = pagealloclow(3, Okernel);	/* Nfrag*Frag */
	if(c->pg == nil || c->ringpg == nil){
		giveup(c, "no memory for it");
		return;
	}
	c->bdl = (Bd*)pageva(c->pg);
	pcimaster(p, 1);
	if(reset(c) < 0){
		giveup(c, "no codec ready");
		return;
	}
	wmix(c, Pcmvol, Zerodb);
	wmix(c, Powerdown, rmix(c, Powerdown) & ~Eapd);
	c->regs[0] = Master;
	c->maxatt[0] = steps(c, Master);
	c->audio.outs[0] = outnames[0];
	n = 1;
	if(rmix(c, Reset) & Hpout){
		c->regs[n] = Hpvol;
		c->maxatt[n] = steps(c, Hpvol);
		c->audio.outs[n++] = outnames[1];
	}
	c->audio.rates = rates(c);
	c->audio.name = name;
	c->audio.ctlr = c;
	c->audio.ring = pageva(c->ringpg);
	c->audio.nfrag = Nfrag;
	c->audio.frag = Frag;
	c->audio.tail = Tail;
	c->audio.out = 0;
	c->audio.start = start;
	c->audio.stop = stop;
	c->audio.pos = pos;
	c->audio.volume = setvolume;
	c->audio.setout = setout;
	print("torch: ac97 %d.%d.%d: codec %04x:%04x\n", p->bdf >> 8, (p->bdf >> 3) & 31, p->bdf & 7,
		rmix(c, Vendor1), rmix(c, Vendor2));
	if(audioadd(&c->audio) < 0){
		giveup(c, "left alone");
		return;
	}
	if(pcilineenable(p, intr, c, name) < 0)
		print("torch: ac97 %d.%d.%d: no interrupts: polled\n", p->bdf >> 8, (p->bdf >> 3) & 31, p->bdf & 7);
	p->driver = name;
}
