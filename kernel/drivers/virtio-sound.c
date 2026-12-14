#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "virtio.h"

/*
 * virtio-sound (Virtual I/O Device Version 1.2, OASIS, 5.14): QEMU's. A
 * stream is set up, started and stopped by requests on the control queue;
 * what it plays is given on the transmit queue, a buffer at a time, each a
 * header saying which stream and then the samples, and the device gives it
 * back, a status written after it, when it has played it.
 *
 * The device copies what it plays, so #A's ring isn't played where it is:
 * Inflight buffers of the driver's own go round, each filled with the ring's
 * next fragment (audiotake) as it comes back. The device has no volume (its
 * controls are version 1.3's): the samples are scaled as they're copied.
 * A buffer given back with a status that isn't Sok stops the giving: the
 * device's place stops moving, and #A says it has stopped.
 *
 * The event queue is given empty buffers, as the driver must; what comes
 * back on it (jacks plugged, a period played, an xrun) is put back unread.
 */

enum {
	Typesound = 25,

	/* the configuration (5.14.4) */
	Cfgstreams = 4,

	Qctl	= 0,
	Qevent	= 1,
	Qtx	= 2,
	Qrx	= 3,
	Nvq	= 4,
	Qsize	= 16,

	/* requests and their answers (5.14.6) */
	Rpcminfo = 0x100,
	Rsetparams = 0x101,
	Rprepare = 0x102,
	Rrelease = 0x103,
	Rstart	= 0x104,
	Rstop	= 0x105,
	Sok	= 0x8000,

	Doutput	= 0,		/* a stream's direction */
	Fmts16	= 5,		/* VIRTIO_SND_PCM_FMT_S16, a bit of formats */
	Maxstreams = 8,

	Nfrag	= 8,
	Frag	= 4096,
	Inflight = 4,		/* buffers the device has, 93 ms at 44,100 Hz */
	Tail	= Inflight + 1,	/* the last written comes back once Inflight more have been given */
	Nevent	= 4,
	Eventlen = 8,		/* struct virtio_snd_event: a code and a word */
	Cmdms	= 1000,
	Stopms	= 1000,
	Pollms	= 5,
	Idlems	= 1000,

	Unity	= 65536,	/* the gain at 0 dB */
};

/* 0.75 dB less, 10^(-0.75/20), times 2^32: from 0 dB at volume 100, 74.25 dB down at 1 */
static const u64 stepgain = 3939670144ULL;

/* the requests' and answers' layouts (5.14.6) */
typedef struct Query Query;
struct Query {
	u32	code;
	u32	start;
	u32	count;
	u32	size;
};

typedef struct Pcminfo Pcminfo;
struct Pcminfo {
	u32	nid;
	u32	features;
	u64	formats;
	u64	rates;
	u8	dir;
	u8	chmin;
	u8	chmax;
	u8	pad[5];
};

typedef struct Pcmreq Pcmreq;
struct Pcmreq {
	u32	code;
	u32	stream;
};

typedef struct Params Params;
struct Params {
	u32	code;
	u32	stream;
	u32	bufbytes;
	u32	periodbytes;
	u32	features;
	u8	channels;
	u8	format;
	u8	rate;
	u8	pad;
};

/* a buffer on the transmit queue: the device reads to status, and writes the rest */
typedef struct Txbuf Txbuf;
struct Txbuf {
	u32	stream;
	uchar	data[Frag];
	u32	status;
	u32	latency;
};

typedef struct Vsnd Vsnd;
struct Vsnd {
	Audio	audio;
	Vdev	*d;
	int	stream;
	uchar	*req;
	uchar	*resp;
	Txbuf	*buf[Inflight];
	u32	*ev;		/* Nevent events' room, the device's to write */
	QLock	tl;		/* the transmit queue, running, held and txerr */
	int	running;	/* buffers that come back are filled and given again */
	u32	held;		/* a bit for each buffer the device has */
	u32	txerr;		/* the first status not Sok that one came back with, or 0 */
	int	gain;
	Rendez	sr;		/* stop's, waiting for the buffers */
};

/* virtio's numbers for audiorates[]' (VIRTIO_SND_PCM_RATE_8000 is 1, after 5512) */
static uchar vrate[Naudiorates] = {1, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12};

/* the first len bytes of req, an answer of rlen into resp; 0 if it's Sok */
static int
request(Vsnd *v, u32 len, u32 rlen)
{
	Vdesc c[2];
	Vq *q;
	u64 start;
	u32 n;

	q = &v->d->vq[Qctl];
	if(v->d->failed)
		return -1;
	memset(v->resp, 0, rlen);
	c[0] = (Vdesc){PADDR(v->req), len, 0, 0};
	c[1] = (Vdesc){PADDR(v->resp), rlen, Dwrite, 0};
	vqput(q, c, 2);
	/* spun for, as at boot there's nothing to sleep: the device answers at once */
	start = archns();
	while(!vqready(q)){
		if(archns() - start > Cmdms*1000000ULL){
			print("torch: virtio-sound: no answer to request %#x\n", ((u32*)v->req)[0]);
			vdevfail(v->d);
			return -1;
		}
		archpause();
	}
	vqget(q, &n);
	return n >= 4 && ((u32*)v->resp)[0] == Sok ? 0 : -1;
}

static int
pcm(Vsnd *v, int code)
{
	*(Pcmreq*)v->req = (Pcmreq){code, v->stream};
	return request(v, sizeof(Pcmreq), 4);
}

static void
scale(uchar *p, int gain)
{
	short *s;
	int i;

	if(gain == Unity)
		return;
	s = (short*)p;
	for(i = 0; i < Frag/2; i++)
		s[i] = (int)s[i] * gain / Unity;
}

/* tl is held: buffer i, the ring's next fragment in it, to the device */
static void
give(Vsnd *v, int i)
{
	Vdesc c[2];
	Txbuf *b;

	b = v->buf[i];
	audiotake(&v->audio, b->data);
	scale(b->data, v->gain);
	b->stream = v->stream;
	b->status = 0;
	c[0] = (Vdesc){PADDR(b), sizeof b->stream + Frag, 0, 0};
	c[1] = (Vdesc){PADDR(&b->status), sizeof b->status + sizeof b->latency, Dwrite, 0};
	vqaddchain(&v->d->vq[Qtx], 2*i, c, 2);
	v->held |= 1<<i;
}

/*
 * tl is held: the buffers the device has given back, given again while it's
 * running and they came back played. One it hasn't got is a device that makes
 * no sense, and ignored.
 */
static void
reclaim(Vsnd *v)
{
	Vq *q;
	u32 len;
	int id, i, n;

	q = &v->d->vq[Qtx];
	n = 0;
	while((id = vqget(q, &len)) >= 0){
		i = id/2;
		if(id % 2 != 0 || i >= Inflight || (v->held & 1<<i) == 0)
			continue;
		v->held &= ~(1<<i);
		if(v->running && v->txerr == 0 && v->buf[i]->status != Sok){
			v->txerr = v->buf[i]->status;
			print("torch: virtio-sound: a buffer came back with status %#x\n", v->txerr);
		}
		if(v->running && v->txerr == 0){
			give(v, i);
			n++;
		}
	}
	if(n > 0)
		vqkick(q);
}

/* what came back on the event queue given back, unread */
static void
events(Vsnd *v)
{
	Vq *q;
	u32 len;
	int i, n;

	q = &v->d->vq[Qevent];
	for(n = 0; (i = vqget(q, &len)) >= 0; n++)
		if(i < Nevent)
			vqadd(q, i, PADDR(v->ev + 2*i), Eventlen, Dwrite);
	if(n > 0)
		vqkick(q);
}

static void
sndproc(void *a)
{
	Vsnd *v;
	Vq *q;

	v = a;
	q = &v->d->vq[Qtx];
	bigunlock();
	for(;;){
		qlock(&v->tl);
		reclaim(v);
		events(v);
		qunlock(&v->tl);
		tsleepkeep(&q->r, vqready, q, v->running && !v->d->intr ? Pollms : Idlems);
	}
}

static void
stop(Audio *a)
{
	Vsnd *v;
	u64 t;
	u32 held;

	v = a->ctlr;
	qlock(&v->tl);
	v->running = 0;
	qunlock(&v->tl);
	pcm(v, Rstop);
	pcm(v, Rrelease);	/* it gives back what it has */
	t = archns();
	for(;;){
		qlock(&v->tl);
		reclaim(v);
		held = v->held;
		qunlock(&v->tl);
		if(held == 0 || v->d->failed)
			break;
		if(archns() - t > Stopms*1000000ULL){
			print("torch: virtio-sound: the device kept buffers %#x\n", held);
			vdevfail(v->d);	/* they can't be given again: no more from it */
			break;
		}
		tsleepkeep(&v->sr, return0, nil, Pollms);
	}
}

static int
start(Audio *a, int rate)
{
	Vsnd *v;
	int i, r;

	v = a->ctlr;
	for(r = 0; r < Naudiorates && audiorates[r] != rate; r++)
		;
	if(r == Naudiorates || (a->rates & 1<<r) == 0 || v->d->failed)
		return -1;
	*(Params*)v->req = (Params){Rsetparams, v->stream, Inflight*Frag, Frag, 0, 2, Fmts16, vrate[r], 0};
	if(request(v, sizeof(Params), 4) < 0 || pcm(v, Rprepare) < 0)
		return -1;
	/* filled and given before it starts, so it has something to play */
	qlock(&v->tl);
	v->txerr = 0;
	for(i = 0; i < Inflight; i++)
		give(v, i);
	vqkick(&v->d->vq[Qtx]);
	v->running = 1;
	qunlock(&v->tl);
	if(pcm(v, Rstart) < 0){
		stop(a);
		return -1;
	}
	return 0;
}

static char*
volume(Audio *a, int pct)
{
	Vsnd *v;
	u64 g;
	int i;

	v = a->ctlr;
	g = 0;
	if(pct > 0)
		for(g = 1ULL<<32, i = pct; i < 100; i++)
			g = g * stepgain >> 32;		/* in 32 bits of fraction, so the steps' rounding doesn't add up */
	v->gain = g >> 16;
	return nil;
}

static char*
setout(Audio *a, int i)
{
	USED(a);
	USED(i);
	return nil;
}

/* the first output stream that plays 16-bit stereo, and its rates as audiorates' bits; -1 if there's none */
static int
findstream(Vsnd *v, int n, u32 *rates)
{
	Pcminfo pi;
	int i, j;

	if(n > Maxstreams)
		n = Maxstreams;
	*(Query*)v->req = (Query){Rpcminfo, 0, n, sizeof(Pcminfo)};
	if(n == 0 || request(v, sizeof(Query), 4 + n*sizeof(Pcminfo)) < 0)
		return -1;
	for(i = 0; i < n; i++){
		memmove(&pi, v->resp + 4 + i*sizeof pi, sizeof pi);
		if(pi.dir != Doutput || (pi.formats & 1ULL<<Fmts16) == 0 || pi.chmin > 2 || pi.chmax < 2)
			continue;
		*rates = 0;
		for(j = 0; j < Naudiorates; j++)
			if(pi.rates & 1ULL<<vrate[j])
				*rates |= 1<<j;
		if(*rates != 0)
			return i;
	}
	return -1;
}

static void
giveup(Vsnd *v, char *why)
{
	print("torch: virtio-sound: %s\n", why);
	vdevfail(v->d);
}

void
virtiosoundprobe(Pcidev *p)
{
	static char name[] = "vsound";
	static char *outs[] = {"line"};
	Vsnd *v;
	Vdev *d;
	int i, n;

	if((d = vdevopen(p, Typesound)) == nil)
		return;
	n = vdevcfg32(d, Cfgstreams);
	v = malloc(sizeof *v);
	if(v == nil){
		vdevfail(d);
		return;
	}
	v->d = d;
	v->req = malloc(sizeof(Params) + sizeof(Query));
	v->resp = malloc(4 + Maxstreams*sizeof(Pcminfo));
	v->audio.ring = malloc(Nfrag*Frag);
	v->ev = malloc(Nevent*Eventlen);
	for(i = 0; i < Inflight; i++)
		v->buf[i] = malloc(sizeof(Txbuf));
	for(i = 0; i < Inflight && v->buf[i] != nil; i++)
		;
	if(v->req == nil || v->resp == nil || v->audio.ring == nil || v->ev == nil || i < Inflight){
		giveup(v, "no memory for it");
		return;
	}
	if(vdevstart(d, 1ULL<<Fversion1, Nvq, Qsize, name) < 0){
		print("torch: virtio-sound: the device refused to start\n");
		return;			/* v stays: the interrupt may be its device's now */
	}
	for(i = 0; i < Nevent; i++)
		vqadd(&d->vq[Qevent], i, PADDR(v->ev + 2*i), Eventlen, Dwrite);
	vqkick(&d->vq[Qevent]);
	if((v->stream = findstream(v, n, &v->audio.rates)) < 0){
		giveup(v, "no stream it can play");
		return;
	}
	v->audio.name = name;
	v->audio.ctlr = v;
	v->audio.nfrag = Nfrag;
	v->audio.frag = Frag;
	v->audio.tail = Tail;
	v->audio.outs[0] = outs[0];
	v->audio.out = 0;
	v->audio.start = start;
	v->audio.stop = stop;
	v->audio.pos = nil;
	v->audio.volume = volume;
	v->audio.setout = setout;
	if(kproc(name, sndproc, v) == nil){
		giveup(v, "no memory for it");
		return;
	}
	if(audioadd(&v->audio) < 0){
		giveup(v, "left alone");
		return;
	}
	p->driver = name;
	print("torch: virtio-sound: stream %d of %d\n", v->stream, n);
}
