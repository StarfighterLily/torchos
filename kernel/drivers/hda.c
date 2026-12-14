#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * Intel High Definition Audio (Intel's "High Definition Audio
 * Specification", revision 1.0a; section numbers are its): QEMU's
 * intel-hda, VirtualBox's, and laptops since 2005. #A's ring
 * (port/devaudio.c) is the buffer of the first output stream, a buffer
 * descriptor a fragment, each asking for an interrupt when it's done.
 *
 * The codecs on the link are spoken to through the CORB, commands the
 * controller fetches, and answer in the RIRB, which this waits on by
 * spinning: a codec answers in microseconds, and only setting up, starting,
 * stopping and the volume ask anything.
 *
 * In a codec's audio function group, the outputs are pin widgets whose
 * configuration (which the board's maker sets) says speaker, headphone or
 * line out, and that aren't digital or connected to nothing. For each is
 * found a path back through mixers and selectors to an analog converter
 * (DAC), which the stream is given to; the amplifier nearest that converter
 * is the volume, the others on the path are at 0 dB. An output may have
 * more than one pin (a laptop's speakers can be two).
 */

enum {
	/* the controller's registers (3.3) */
	Gcap	= 0x00,
	Gctl	= 0x08,
	Statests = 0x0e,
	Intctl	= 0x20,
	Intsts	= 0x24,
	Corblbase = 0x40,
	Corbubase = 0x44,
	Corbwp	= 0x48,
	Corbrp	= 0x4a,
	Corbctl	= 0x4c,
	Corbsts	= 0x4d,
	Corbsize = 0x4e,
	Rirblbase = 0x50,
	Rirbubase = 0x54,
	Rirbwp	= 0x58,
	Rintcnt	= 0x5a,
	Rirbctl	= 0x5c,
	Rirbsts	= 0x5d,
	Rirbsize = 0x5e,
	Sd0	= 0x80,		/* stream descriptors, the input streams' first */
	Sdlen	= 0x20,
	Reglen	= 0x1000,

	/* a stream descriptor's (3.3.35 to 3.3.45) */
	Sdctl	= 0x00,		/* 3 bytes: the stream's number in the third's top 4 bits */
	Sdsts	= 0x03,
	Sdlpib	= 0x04,		/* where in the buffer it is */
	Sdcbl	= 0x08,
	Sdlvi	= 0x0c,
	Sdfmt	= 0x12,
	Sdbdpl	= 0x18,
	Sdbdpu	= 0x1c,

	Ok64	= 1<<0,		/* Gcap: addresses of 64 bits */
	Crst	= 1<<0,		/* Gctl: out of reset */
	Cie	= 1<<30,	/* Intctl */
	Corbrprst = 1<<15,
	Run	= 1<<1,		/* Corbctl and Sdctl */
	Rirbwprst = 1<<15,
	Rintctl	= 1<<0,		/* Rirbctl: Rintfl is set (the CPU is interrupted only if Intctl has Cie) */
	Rirbdmaen = 1<<1,
	Rintfl	= 1<<0,		/* Rirbsts: Rintcnt responses have come */
	Rirbois	= 1<<2,		/* the RIRB overran */
	Srst	= 1<<0,		/* Sdctl */
	Ioce	= 1<<2,
	Bcis	= 1<<2,		/* Sdsts: a buffer descriptor with IOC is done */
	Fifoe	= 1<<3,
	Dese	= 1<<4,
	Unsol	= 1<<4,		/* a response's second word: unsolicited */

	/* verbs (7.3.3), as 12 bits; the 4-bit ones are 0x200, 0x300, 0xa00, 0xb00, with 16 bits of payload */
	Vsetfmt	= 0x200,
	Vsetamp	= 0x300,
	Vparam	= 0xf00,
	Vgetconnlist = 0xf02,
	Vsetconnsel = 0x701,
	Vsetpower = 0x705,
	Vsetstream = 0x706,
	Vsetpinctl = 0x707,
	Vgetsense = 0xf09,
	Vsetsense = 0x709,
	Vseteapd = 0x70c,
	Vgetconfig = 0xf1c,

	/* parameters (7.3.4) */
	Pvendor	= 0x00,
	Pnodes	= 0x04,		/* the first node below, and how many */
	Pfgtype	= 0x05,
	Pwcaps	= 0x09,
	Ppcm	= 0x0a,
	Ppincaps = 0x0c,
	Pinamp	= 0x0d,
	Pconnlen = 0x0e,
	Poutamp	= 0x12,

	Afg	= 0x01,		/* Pfgtype: the audio function group */

	/* a widget's capabilities (7.3.4.6) */
	Winamp	= 1<<1,
	Woutamp	= 1<<2,
	Wampovr	= 1<<3,		/* its own amplifiers' parameters, not the group's */
	Wconn	= 1<<8,
	Wdigital = 1<<9,
	Wpower	= 1<<10,
	Tdac	= 0,		/* its type, bits 23:20 */
	Tmix	= 2,
	Tsel	= 3,
	Tpin	= 4,

	/* a pin's capabilities (7.3.4.9) */
	Ptrigger = 1<<1,	/* sensing must be asked for */
	Ppresence = 1<<2,
	Phpdrive = 1<<3,
	Pout	= 1<<4,
	Phdmi	= 1<<7,
	Peapd	= 1<<16,
	Pdp	= 1<<24,

	/* a pin's widget control (7.3.3.13) */
	Pctlhp	= 1<<7,
	Pctlout	= 1<<6,

	/* an amplifier's capabilities (7.3.4.10) and setting (7.3.3.7) */
	Setout	= 1<<15,
	Setin	= 1<<14,
	Setboth	= 3<<12,	/* left and right */
	Mute	= 1<<7,

	Pcm16	= 1<<17,	/* Ppcm: 16-bit samples */
	Eapd	= 1<<1,

	/* a pin's configuration (7.3.3.31): what's connected, and what it is */
	Cfgnone	= 1,
	Devline	= 0,
	Devspeaker = 1,
	Devhp	= 2,

	Maxnid	= 128,		/* node ids are 7 bits */
	Maxconn	= 32,
	Maxdepth = 6,		/* pin, four mixers or selectors, converter */
	Maxpins	= 3,
	Tag	= 1,		/* the stream's number on the link */
	Nfrag	= 8,
	Frag	= 4096,
	Tail	= 3,		/* fragments past the last: LPIB is what's fetched, ahead of a FIFO and the codec's buffer (QEMU's: 2 fragments) */
	Cmdms	= 100,
	Resetms	= 100,
	Ccmulti	= 0x04,		/* PCI class: multimedia, subclass HD audio */
	Ccsubhda = 0x03,
};

/* the top bits, apart, so the enum above stays signed */
enum {
	Gie	= 1u<<31,	/* Intctl */
	Ampmute	= 1u<<31,	/* an amplifier can be muted */
	Present	= 1u<<31,	/* Vgetsense's answer */
};

typedef struct Bd Bd;
struct Bd {
	u64	addr;
	u32	len;
	u32	ioc;
};

typedef struct Widget Widget;
struct Widget {
	u8	type;
	u8	nconn;
	u32	caps;
	u32	pincaps;
	u32	cfg;
	u32	inamp, outamp;	/* their parameters */
	u32	pcm;
	u8	conn[Maxconn];
};

/* a pin's way to a converter: nid[0] the pin, nid[n-1] the converter, idx[i] which of nid[i]'s connections is nid[i+1] */
typedef struct Way Way;
struct Way {
	int	n;
	u8	nid[Maxdepth];
	u8	idx[Maxdepth];
	int	vol;		/* the node whose output amplifier is the volume, or -1 */
};

typedef struct Out Out;
struct Out {
	int	dev;		/* Devspeaker... */
	int	nway;
	Way	way[Maxpins];
};

typedef struct Hda Hda;
struct Hda {
	Audio	audio;
	Pcidev	*pci;
	volatile u8 *r;
	Page	*pg;		/* the CORB, the RIRB and the buffer descriptors */
	Page	*ringpg;
	volatile u32 *corb;
	volatile u32 *rirb;	/* two words a response */
	volatile Bd *bdl;
	int	ncorb, nrirb;
	int	corbwp, rirbrp;
	int	sd;		/* the output stream's descriptor */
	int	cad;		/* the codec */
	int	afg;
	Widget	*w;		/* by node id */
	Out	out[Maxaudioouts];
	int	nout;
	int	running;
	u32	fmt;
	int	vol;
	int	dead;		/* the codec missed an answer: asked nothing more */
};

static char *outname[] = {
	[Devline] = "line",
	[Devspeaker] = "speaker",
	[Devhp] = "headphone",
};

static u8 r8(Hda *c, int off) { return *(volatile u8*)(c->r + off); }
static u16 r16(Hda *c, int off) { return *(volatile u16*)(c->r + off); }
static u32 r32(Hda *c, int off) { return *(volatile u32*)(c->r + off); }
static void w8(Hda *c, int off, u8 v) { *(volatile u8*)(c->r + off) = v; }
static void w16(Hda *c, int off, u16 v) { *(volatile u16*)(c->r + off) = v; }
static void w32(Hda *c, int off, u32 v) { *(volatile u32*)(c->r + off) = v; }

static void
spin(u64 us)
{
	u64 t;

	for(t = archns(); archns() - t < us*1000; )
		;
}

/* until the bits of an 8-bit register are as wanted, or ms have passed: -1 then */
static int
wait8(Hda *c, int off, u8 mask, u8 want, int ms)
{
	u64 t;

	for(t = archns(); (r8(c, off) & mask) != want; )
		if(archns() - t > (u64)ms*1000000)
			return -1;
	return 0;
}

/* a command to the codec at cad, and its answer in *resp: -1 if none comes */
static int
cmd(Hda *c, int nid, int verb, int payload, u32 *resp)
{
	u64 t;
	int wp;

	if(c->dead)
		return -1;
	/* an answer that came after its command was given up on isn't this one's */
	c->rirbrp = (r16(c, Rirbwp) & 0xff) % c->nrirb;
	wp = (c->corbwp + 1) % c->ncorb;
	c->corb[wp] = (u32)c->cad<<28 | (u32)nid<<20 | (u32)verb<<8 | (u32)payload;
	coherence();
	w16(c, Corbwp, wp);
	c->corbwp = wp;
	for(t = archns(); archns() - t < (u64)Cmdms*1000000; ){
		while(c->rirbrp != (r16(c, Rirbwp) & 0xff) % c->nrirb){
			c->rirbrp = (c->rirbrp + 1) % c->nrirb;
			/* the count of responses begun again: QEMU's controller takes no more commands until it is */
			w8(c, Rirbsts, Rintfl|Rirbois);
			coherence();
			if(c->rirb[2*c->rirbrp + 1] & Unsol)
				continue;
			*resp = c->rirb[2*c->rirbrp];
			return 0;
		}
	}
	/* one missing answer and not another 100 ms for each of the widgets */
	c->dead = 1;
	print("torch: hda %d.%d.%d: codec %d doesn't answer\n", c->pci->bdf >> 8, (c->pci->bdf >> 3) & 31, c->pci->bdf & 7, c->cad);
	return -1;
}

/* a command whose answer doesn't matter: -1 if there's none */
static int
put(Hda *c, int nid, int verb, int payload)
{
	u32 r;

	return cmd(c, nid, verb, payload, &r);
}

/* a parameter, or 0 if the codec doesn't answer (which nothing has) */
static u32
param(Hda *c, int nid, int p)
{
	u32 r;

	if(cmd(c, nid, Vparam, p, &r) < 0)
		return 0;
	return r;
}

/* the controller reset, and the codecs with it (4.2.2) */
static int
reset(Hda *c)
{
	u64 t;

	w8(c, Corbctl, 0);
	w8(c, Rirbctl, 0);
	wait8(c, Corbctl, Run, 0, 1);
	wait8(c, Rirbctl, Rirbdmaen, 0, 1);
	w32(c, Gctl, r32(c, Gctl) & ~Crst);
	for(t = archns(); r32(c, Gctl) & Crst; )
		if(archns() - t > (u64)Resetms*1000000)
			return -1;
	spin(100);		/* in reset for 100 µs at least (5.5.1.2) */
	w32(c, Gctl, r32(c, Gctl) | Crst);
	for(t = archns(); (r32(c, Gctl) & Crst) == 0; )
		if(archns() - t > (u64)Resetms*1000000)
			return -1;
	spin(1000);		/* the codecs ask for addresses within 521 µs (4.3) */
	return 0;
}

/* the size, of 2, 16 or 256 entries, that a CORB or RIRB can be: the largest, and its entries */
static int
ringsize(Hda *c, int off, int *n)
{
	u8 cap;

	cap = r8(c, off) >> 4;
	if(cap & 4){
		*n = 256;
		return 2;
	}
	if(cap & 2){
		*n = 16;
		return 1;
	}
	*n = 2;
	return 0;
}

static void
cmdio(Hda *c)
{
	uintptr pa;

	pa = pagepa(c->pg);
	w8(c, Corbsize, (r8(c, Corbsize) & ~3) | ringsize(c, Corbsize, &c->ncorb));
	w32(c, Corblbase, pa);
	w32(c, Corbubase, (u64)pa >> 32);
	/* the read pointer reset: some controllers show the bit set until it's cleared, QEMU's never */
	w16(c, Corbrp, Corbrprst);
	for(u64 t = archns(); (r16(c, Corbrp) & Corbrprst) == 0 && archns() - t < 1000000; )
		;
	w16(c, Corbrp, 0);
	for(u64 t = archns(); (r16(c, Corbrp) & Corbrprst) && archns() - t < 1000000; )
		;
	w16(c, Corbwp, 0);
	c->corbwp = 0;
	w8(c, Corbctl, Run);

	w8(c, Rirbsize, (r8(c, Rirbsize) & ~3) | ringsize(c, Rirbsize, &c->nrirb));
	w32(c, Rirblbase, pa + 1024);
	w32(c, Rirbubase, (u64)(pa + 1024) >> 32);
	w16(c, Rirbwp, Rirbwprst);
	c->rirbrp = 0;
	w16(c, Rintcnt, 1);
	/* Rintctl as Linux has it: QEMU's controller counts responses only towards Rintfl, and stops when it can't */
	w8(c, Rirbctl, Rirbdmaen|Rintctl);
}

/* a widget's amplifier's parameters, its own or the group's */
static u32
ampcaps(Hda *c, int nid, int p)
{
	if(c->w[nid].caps & Wampovr)
		return param(c, nid, p);
	return param(c, c->afg, p);
}

/* nid's connections, as many as fit: ranges (an entry with its top bit set) filled in */
static void
connlist(Hda *c, Widget *w, int nid)
{
	u32 len, r, e, prev;
	int i, k, per, bits, n;

	len = param(c, nid, Pconnlen);
	n = len & 0x7f;
	per = (len & 0x80) ? 2 : 4;	/* long or short entries in each answer */
	bits = 32 / per;
	prev = 0;
	for(i = 0; i < n; i += per){
		if(cmd(c, nid, Vgetconnlist, i, &r) < 0)
			return;
		for(k = 0; k < per && i + k < n; k++){
			e = (r >> (k*bits)) & ((1u << bits) - 1);
			if(e & (1u << (bits-1))){
				e &= (1u << (bits-1)) - 1;
				while(prev != 0 && prev < e && w->nconn < Maxconn)
					w->conn[w->nconn++] = ++prev;
			}else if(w->nconn < Maxconn)
				w->conn[w->nconn++] = e;
			prev = e;
		}
	}
}

/* a way from nid, at depth d of it, to an analog converter, depth first; 0 if there's one */
static int
route(Hda *c, Way *wy, int nid, int d)
{
	Widget *w;
	int i, j, next;

	w = &c->w[nid];
	wy->nid[d] = nid;
	if(w->type == Tdac && w->caps != 0){
		if((w->caps & Wdigital) || (w->pcm & Pcm16) == 0)
			return -1;
		wy->n = d + 1;
		return 0;
	}
	if(d > 0 && w->type != Tmix && w->type != Tsel)
		return -1;
	if(d + 1 >= Maxdepth)
		return -1;
	for(i = 0; i < w->nconn; i++){
		next = w->conn[i];
		if(next >= Maxnid)
			continue;
		for(j = 0; j <= d && wy->nid[j] != next; j++)
			;
		if(j <= d)
			continue;
		wy->idx[d] = i;
		if(route(c, wy, next, d+1) == 0)
			return 0;
	}
	return -1;
}

/* the gain that is 0 dB on an amplifier, or as near as it goes */
static int
zerodb(u32 caps)
{
	int off, steps;

	off = caps & 0x7f;
	steps = (caps >> 8) & 0x7f;
	return off < steps ? off : steps;
}

static void
findvol(Hda *c, Way *wy)
{
	int i, nid;

	wy->vol = -1;
	for(i = wy->n - 1; i >= 0; i--){
		nid = wy->nid[i];
		if((c->w[nid].caps & Woutamp) && ((c->w[nid].outamp >> 8) & 0x7f) != 0){
			wy->vol = nid;
			return;
		}
	}
}

/* the codec's widgets, and the outputs they make; -1 if it has none */
static int
survey(Hda *c)
{
	Widget *w;
	Out *o;
	Way wy;
	u32 n, caps, kind;
	int nid, first, count, dev, i;

	put(c, c->afg, Vsetpower, 0);	/* D0 */
	n = param(c, c->afg, Pnodes);
	first = (n >> 16) & 0xff;
	count = n & 0xff;
	if(first + count > Maxnid)
		count = Maxnid - first;
	for(nid = first; nid < first + count; nid++){
		w = &c->w[nid];
		caps = param(c, nid, Pwcaps);
		w->caps = caps;
		w->type = (caps >> 20) & 0xf;
		if(caps & Wpower)
			put(c, nid, Vsetpower, 0);
		if(caps & Winamp)
			w->inamp = ampcaps(c, nid, Pinamp);
		if(caps & Woutamp)
			w->outamp = ampcaps(c, nid, Poutamp);
		if(w->type == Tdac){
			w->pcm = param(c, nid, Ppcm);
			if((caps & (1<<4)) == 0 || (w->pcm & 0xfff) == 0)	/* no format of its own: the group's */
				w->pcm = param(c, c->afg, Ppcm);
		}
		if(w->type == Tpin){
			w->pincaps = param(c, nid, Ppincaps);
			if(cmd(c, nid, Vgetconfig, 0, &w->cfg) < 0)
				return -1;
		}
		if(caps & Wconn)
			connlist(c, w, nid);
	}
	for(nid = first; nid < first + count; nid++){
		w = &c->w[nid];
		if(w->type != Tpin || (w->pincaps & Pout) == 0 || (w->pincaps & (Phdmi|Pdp)) || (w->caps & Wdigital))
			continue;
		if((w->cfg >> 30) == Cfgnone)
			continue;
		dev = (w->cfg >> 20) & 0xf;
		if(dev != Devline && dev != Devspeaker && dev != Devhp)
			continue;
		memset(&wy, 0, sizeof wy);
		if(route(c, &wy, nid, 0) < 0)
			continue;
		findvol(c, &wy);
		for(i = 0; i < c->nout && c->out[i].dev != dev; i++)
			;
		if(i == c->nout){
			if(c->nout == Maxaudioouts)
				continue;
			c->out[c->nout++].dev = dev;
		}
		o = &c->out[i];
		if(o->nway < Maxpins)
			o->way[o->nway++] = wy;
	}
	if(c->nout == 0)
		return -1;
	/* the rates every converter has */
	kind = 0xfff;
	for(i = 0; i < c->nout; i++)
		for(int j = 0; j < c->out[i].nway; j++){
			Way *p = &c->out[i].way[j];
			kind &= c->w[p->nid[p->n-1]].pcm;
		}
	c->audio.rates = kind & ((1<<Naudiorates) - 1);
	return c->audio.rates != 0 ? 0 : -1;
}

/* is something plugged into a headphone pin? */
static int
plugged(Hda *c, Out *o)
{
	u32 r;
	int i, nid;

	for(i = 0; i < o->nway; i++){
		nid = o->way[i].nid[0];
		if((c->w[nid].pincaps & Ppresence) == 0)
			continue;
		if(c->w[nid].pincaps & Ptrigger)
			put(c, nid, Vsetsense, 0);
		if(cmd(c, nid, Vgetsense, 0, &r) == 0 && (r & Present))
			return 1;
	}
	return 0;
}

static char Enoanswer[] = "the codec doesn't answer";

static char*
setvolume(Audio *a, int pct)
{
	Hda *c;
	Out *o;
	Way *wy;
	u32 caps;
	int i, k, nid, mute, g;

	c = a->ctlr;
	c->vol = pct;
	o = &c->out[a->out];
	for(i = 0; i < o->nway; i++){
		wy = &o->way[i];
		/* silence on the volume's amplifier, or the first on the way that can be muted */
		mute = -1;
		for(k = wy->n - 1; k >= 0 && mute < 0; k--){
			nid = wy->nid[k];
			if((c->w[nid].caps & Woutamp) && (c->w[nid].outamp & Ampmute) && (nid == wy->vol || wy->vol < 0
			|| (c->w[wy->vol].outamp & Ampmute) == 0))
				mute = nid;
		}
		if((nid = wy->vol) >= 0){
			/* 0 dB at most: a gain above it would amplify (its offset is the gain that's 0 dB) */
			caps = c->w[nid].outamp;
			g = (pct * zerodb(caps) + 50) / 100;
			if(put(c, nid, Vsetamp, Setout|Setboth | (pct == 0 && nid == mute ? Mute : 0) | g) < 0)
				return Enoanswer;
		}
		if(mute >= 0 && mute != wy->vol)
			if(put(c, mute, Vsetamp, Setout|Setboth | (pct == 0 ? Mute : 0) | zerodb(c->w[mute].outamp)) < 0)
				return Enoanswer;
	}
	return nil;
}

/* the stream given to the converters of output i, or taken from them (tag 0) */
static int
streamto(Hda *c, int i, int tag)
{
	Out *o;
	int j, dac;

	o = &c->out[i];
	for(j = 0; j < o->nway; j++){
		dac = o->way[j].nid[o->way[j].n - 1];
		if(put(c, dac, Vsetstream, tag<<4) < 0)
			return -1;
		if(tag != 0 && put(c, dac, Vsetfmt, c->fmt) < 0)
			return -1;
	}
	return 0;
}

/* one pin's way made: selectors set, mixers' other inputs muted, amplifiers at 0 dB */
static int
openway(Hda *c, Way *wy, int dev)
{
	Widget *w;
	int i, k, nid, pin;

	for(i = 0; i < wy->n; i++){
		nid = wy->nid[i];
		w = &c->w[nid];
		if(i < wy->n - 1 && w->nconn > 1 && w->type != Tmix)
			if(put(c, nid, Vsetconnsel, wy->idx[i]) < 0)
				return -1;
		if(i > 0 && i < wy->n - 1 && (w->caps & Winamp))
			for(k = 0; k < w->nconn && k < 16; k++){
				if(w->type != Tmix && k != wy->idx[i])
					continue;
				if(put(c, nid, Vsetamp, Setin|Setboth | k<<8 | (k == wy->idx[i] ? zerodb(w->inamp) : Mute)) < 0)
					return -1;
			}
		if((w->caps & Woutamp) && nid != wy->vol)
			if(put(c, nid, Vsetamp, Setout|Setboth | zerodb(w->outamp)) < 0)
				return -1;
	}
	nid = wy->nid[0];
	w = &c->w[nid];
	pin = Pctlout;
	if(dev == Devhp && (w->pincaps & Phpdrive))
		pin |= Pctlhp;
	if(put(c, nid, Vsetpinctl, pin) < 0)
		return -1;
	if((w->pincaps & Peapd) && put(c, nid, Vseteapd, Eapd) < 0)
		return -1;
	return 0;
}

static char*
setout(Audio *a, int i)
{
	Hda *c;
	Out *o;
	int j, k;

	c = a->ctlr;
	for(j = 0; j < c->nout; j++){
		if(j == i)
			continue;
		o = &c->out[j];
		for(k = 0; k < o->nway; k++){
			if(put(c, o->way[k].nid[0], Vsetpinctl, 0) < 0)
				return Enoanswer;
			if((c->w[o->way[k].nid[0]].pincaps & Peapd) && put(c, o->way[k].nid[0], Vseteapd, 0) < 0)
				return Enoanswer;
		}
		if(c->running && streamto(c, j, 0) < 0)
			return Enoanswer;
	}
	o = &c->out[i];
	for(k = 0; k < o->nway; k++)
		if(openway(c, &o->way[k], o->dev) < 0)
			return Enoanswer;
	if(c->running && streamto(c, i, Tag) < 0)
		return Enoanswer;
	a->out = i;
	return setvolume(a, c->vol);
}

static int
sdbase(Hda *c)
{
	return Sd0 + Sdlen*c->sd;
}

/* the stream descriptor reset (3.3.35) */
static int
sdreset(Hda *c)
{
	int b;

	b = sdbase(c);
	w8(c, b+Sdctl, r8(c, b+Sdctl) | Srst);
	if(wait8(c, b+Sdctl, Srst, Srst, 10) < 0)
		return -1;
	w8(c, b+Sdctl, r8(c, b+Sdctl) & ~Srst);
	return wait8(c, b+Sdctl, Srst, 0, 10);
}

/* the stream's format (3.7.1): 16 bits, 2 channels, and the rate as a base, multiplied and divided */
static u32
format(int rate)
{
	static struct {
		int	rate;
		u32	fmt;
	} f[] = {
		{8000, 0x0500}, {11025, 0x4300}, {16000, 0x0200}, {22050, 0x4100}, {32000, 0x0a00}, {44100, 0x4000},
		{48000, 0x0000}, {88200, 0x4800}, {96000, 0x0800}, {176400, 0x5800}, {192000, 0x1800},
	};
	int i;

	for(i = 0; i < (int)nelem(f) && f[i].rate != rate; i++)
		;
	return (i < (int)nelem(f) ? f[i].fmt : 0x4000) | 1<<4 | 1;
}

static int
start(Audio *a, int rate)
{
	Hda *c;
	int b, i;

	c = a->ctlr;
	b = sdbase(c);
	c->fmt = format(rate);
	if(sdreset(c) < 0)
		return -1;
	w8(c, b+Sdsts, Bcis|Fifoe|Dese);
	w8(c, b+Sdctl+2, Tag<<4);
	for(i = 0; i < a->nfrag; i++){
		c->bdl[i].addr = PADDR(a->ring + i*a->frag);
		c->bdl[i].len = a->frag;
		c->bdl[i].ioc = 1;
	}
	coherence();
	w32(c, b+Sdcbl, a->nfrag * a->frag);
	w16(c, b+Sdlvi, a->nfrag - 1);
	w16(c, b+Sdfmt, c->fmt);
	w32(c, b+Sdbdpl, PADDR(c->bdl));
	w32(c, b+Sdbdpu, (u64)PADDR(c->bdl) >> 32);
	if(streamto(c, a->out, Tag) < 0)
		return -1;
	c->running = 1;
	w32(c, Intctl, r32(c, Intctl) | Gie | 1u<<c->sd);
	w8(c, b+Sdctl, r8(c, b+Sdctl) | Ioce | Run);
	return 0;
}

static void
stop(Audio *a)
{
	Hda *c;
	int b;

	c = a->ctlr;
	b = sdbase(c);
	w8(c, b+Sdctl, r8(c, b+Sdctl) & ~(Run|Ioce));
	wait8(c, b+Sdctl, Run, 0, 10);
	w8(c, b+Sdsts, Bcis|Fifoe|Dese);
	w32(c, Intctl, r32(c, Intctl) & ~(1u<<c->sd));
	c->running = 0;
	streamto(c, a->out, 0);
}

static usize
pos(Audio *a)
{
	Hda *c;

	c = a->ctlr;
	return r32(c, sdbase(c) + Sdlpib);
}

static void
intr(Ureg *u, void *arg)
{
	Hda *c;
	u32 s;
	int b;

	USED(u);
	c = arg;
	s = r32(c, Intsts);
	if(s == 0 || s == ~0u)
		return;
	if(s & 1u<<c->sd){
		b = sdbase(c);
		w8(c, b+Sdsts, r8(c, b+Sdsts) & (Bcis|Fifoe|Dese));	/* written back, they're cleared */
		audiointr(&c->audio);
	}
	if(s & Cie){
		w8(c, Rirbsts, r8(c, Rirbsts));
		w8(c, Corbsts, r8(c, Corbsts));
	}
}

/* the first codec with an audio function group that has outputs: 0, or -1 */
static int
findcodec(Hda *c, u16 codecs)
{
	u32 n, id;
	int cad, nid, first, count;

	for(cad = 0; cad < 15; cad++){
		if((codecs & 1<<cad) == 0)
			continue;
		c->cad = cad;
		c->dead = 0;
		id = param(c, 0, Pvendor);
		n = param(c, 0, Pnodes);
		first = (n >> 16) & 0xff;
		count = n & 0xff;
		for(nid = first; nid < first + count && nid < Maxnid; nid++){
			if((param(c, nid, Pfgtype) & 0xff) != Afg)
				continue;
			c->afg = nid;
			memset(c->w, 0, Maxnid * sizeof c->w[0]);
			memset(c->out, 0, sizeof c->out);
			c->nout = 0;
			if(survey(c) == 0){
				print("torch: hda %d.%d.%d: codec %d, %04x:%04x\n", c->pci->bdf >> 8, (c->pci->bdf >> 3) & 31,
					c->pci->bdf & 7, cad, id >> 16, id & 0xffff);
				return 0;
			}
		}
	}
	return -1;
}

static void
giveup(Hda *c, char *why)
{
	print("torch: hda %d.%d.%d: %s\n", c->pci->bdf >> 8, (c->pci->bdf >> 3) & 31, c->pci->bdf & 7, why);
	if(c->r != nil){
		w8(c, Corbctl, 0);
		w8(c, Rirbctl, 0);
		w32(c, Gctl, r32(c, Gctl) & ~Crst);
	}
	pcimaster(c->pci, 0);
	if(c->pg != nil)
		pagefree(c->pg);
	if(c->ringpg != nil)
		pagefree(c->ringpg);
	if(c->r != nil)
		vunmap((void*)c->r, Reglen);
	free(c->w);
	free(c);
}

void
hdaprobe(Pcidev *p)
{
	static char name[] = "hda";
	Hda *c;
	Out *o;
	u16 codecs;
	int i, oss;

	if(p->ccrb != Ccmulti || p->ccru != Ccsubhda || p->mem[0].io || p->mem[0].bar == 0 || p->mem[0].size < Reglen)
		return;
	c = malloc(sizeof *c);
	if(c == nil)
		return;
	c->pci = p;
	c->w = malloc(Maxnid * sizeof c->w[0]);
	c->pg = pagealloclow(0, Okernel);
	c->ringpg = pagealloclow(3, Okernel);	/* Nfrag*Frag */
	pcienable(p);
	c->r = vmap(p->mem[0].bar, Reglen);
	if(c->w == nil || c->pg == nil || c->ringpg == nil || c->r == nil){
		giveup(c, "no memory for it");
		return;
	}
	memset(pageva(c->pg), 0, PGSIZE);
	c->corb = (u32*)pageva(c->pg);
	c->rirb = (u32*)((uchar*)pageva(c->pg) + 1024);
	c->bdl = (Bd*)((uchar*)pageva(c->pg) + 3072);	/* 128-byte aligned, as the CORB and RIRB must be too */
	c->sd = (r16(c, Gcap) >> 8) & 0xf;		/* the output streams come after the input streams */
	oss = (r16(c, Gcap) >> 12) & 0xf;
	if(oss == 0){
		giveup(c, "no output streams");
		return;
	}
	pcimaster(p, 1);
	if(reset(c) < 0){
		giveup(c, "it won't reset");
		return;
	}
	codecs = r16(c, Statests);
	w16(c, Statests, codecs);
	cmdio(c);
	if(findcodec(c, codecs & 0x7fff) < 0){
		giveup(c, codecs ? "no codec with an analog output" : "no codecs");
		return;
	}
	for(i = 0; i < c->nout; i++)
		c->audio.outs[i] = outname[c->out[i].dev];
	/* to begin with, headphones if they're in, otherwise the speaker, otherwise a line */
	c->audio.out = 0;
	for(i = 0; i < c->nout; i++){
		o = &c->out[i];
		if(o->dev == Devhp && plugged(c, o)){
			c->audio.out = i;
			break;
		}
		if(o->dev == Devspeaker)
			c->audio.out = i;
		else if(o->dev == Devline && c->out[c->audio.out].dev == Devhp)
			c->audio.out = i;
	}
	c->audio.name = name;
	c->audio.ctlr = c;
	c->audio.ring = pageva(c->ringpg);
	c->audio.nfrag = Nfrag;
	c->audio.frag = Frag;
	c->audio.tail = Tail;
	c->audio.start = start;
	c->audio.stop = stop;
	c->audio.pos = pos;
	c->audio.volume = setvolume;
	c->audio.setout = setout;
	if(audioadd(&c->audio) < 0){
		giveup(c, "left alone");
		return;
	}
	/* only now: a controller given up mustn't be left with a handler */
	if(pciintrenable(p, intr, c, name) < 0 && pcilineenable(p, intr, c, name) < 0)
		print("torch: hda %d.%d.%d: no interrupts: polled\n", p->bdf >> 8, (p->bdf >> 3) & 31, p->bdf & 7);
	p->driver = name;
}
