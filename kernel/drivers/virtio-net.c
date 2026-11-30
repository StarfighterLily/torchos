#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "net.h"
#include "virtio.h"

/*
 * virtio-net (Virtual I/O Device Version 1.2, OASIS, 5.1): QEMU's network
 * card. Two queues, received frames and sent ones, each of Qsize buffers;
 * a buffer holds the device's header (5.1.6: all zeros, since none of the
 * offloads it's for is asked for) and then the frame.
 *
 * A kernel process takes the frames received and gives the device new
 * buffers in their place. Sent ones are freed as more are sent; the device
 * is asked for an interrupt when one has gone only while frames wait for
 * room.
 */

enum {
	Typenet	= 1,

	/* feature bits (5.1.3) */
	Fmac	= 5,
	Fstatus	= 16,

	/* the configuration (5.1.4) */
	Mac	= 0,
	Status	= 6,
	Linkup	= 1,		/* Status's */

	Qrx	= 0,
	Qtx	= 1,
	Nvq	= 2,
	Qsize	= 128,
	Hdrlen	= 12,		/* 5.1.6.1: with VERSION_1 it has num_buffers */
	Rxlen	= Hdrlen + Ethermax + Vlantag,

	Idlems	= 1000,		/* the process looks this often anyway */
	Pollms	= 10,		/* and this, with no interrupt */
};

typedef struct Vnet Vnet;
struct Vnet {
	Ether	ether;
	Vdev	*d;
	uvlong	features;
	Block	*rx[Qsize];
	Lock	txl;		/* the rest */
	Block	*tx[Qsize];
	int	ntx;		/* of them the device has */
};

/* txl held: what the device has sent, freed */
static void
reclaim(Vnet *v)
{
	u32 len;
	int i;

	while((i = vqget(&v->d->vq[Qtx], &len)) >= 0){
		if(v->tx[i] == nil)
			continue;	/* it's told us of one it hadn't got */
		blockfree(v->tx[i]);
		v->tx[i] = nil;
		v->ntx--;
	}
}

static void
transmit(Ether *e)
{
	Vnet *v;
	Block *b;
	Vq *q;
	int i, n;

	v = e->ctlr;
	q = &v->d->vq[Qtx];
	n = 0;
	ilock(&v->txl);
	do{
		reclaim(v);
		for(i = 0; v->ntx < Qsize && (b = etheroget(e)) != nil; v->ntx++){
			while(v->tx[i] != nil)
				i++;
			memset(blockpush(b, Hdrlen), 0, Hdrlen);
			v->tx[i] = b;
			vqadd(q, i, PADDR(b->rp), BLEN(b), 0);
			n++;
		}
		if(n > 0)
			vqkick(q);
		n = 0;
		vqintr(q, v->ntx == Qsize);
		/* room that came before the interrupt was asked for brings none */
	}while(v->ntx == Qsize && vqready(q));
	iunlock(&v->txl);
}

/* give the device b to receive into, as slot i; b's bytes are nothing's until it has */
static void
giverx(Vnet *v, int i, Block *b)
{
	v->rx[i] = b;
	b->rp = b->wp = b->base + Bhdr;
	vqadd(&v->d->vq[Qrx], i, PADDR(b->rp), Rxlen, Dwrite);
}

static int
work(void *a)
{
	Vnet *v;

	v = a;
	return vqready(&v->d->vq[Qrx]) || (v->ntx == Qsize && vqready(&v->d->vq[Qtx]));
}

static void
status(Vnet *v)
{
	if(v->features & 1ULL<<Fstatus)
		v->ether.link = (vdevcfg8(v->d, Status) & Linkup) != 0;
}

static void
netproc(void *a)
{
	Block *b, *nb;
	Vnet *v;
	u32 len;
	Vq *q;
	int i, n;

	v = a;
	q = &v->d->vq[Qrx];
	bigunlock();
	for(;;){
		n = 0;
		while((i = vqget(q, &len)) >= 0){
			b = v->rx[i];
			if(b == nil)
				continue;
			nb = blockalloc(Rxlen);
			if(nb == nil){
				/* this one is lost, so that its buffer can be used again */
				__atomic_add_fetch(&v->ether.overflows, 1, __ATOMIC_RELAXED);
				giverx(v, i, b);
			}else{
				giverx(v, i, nb);
				if(len > Rxlen)
					len = Rxlen;
				b->wp = b->rp + len;
				if(len < Hdrlen)
					blockfree(b);
				else{
					b->rp += Hdrlen;
					etheriq(&v->ether, b);
				}
			}
			if(++n % 16 == 0)
				vqkick(q);
			if(n == Etherround)
				break;
		}
		if(n > 0)
			vqkick(q);
		status(v);
		transmit(&v->ether);
		etherturn(n == Etherround);
		if(n < Etherround)
			tsleepkeep(&q->r, work, v, v->d->intr ? Idlems : Pollms);
	}
}

static int
start(Ether *e)
{
	char name[KNAMELEN];

	snprint(name, sizeof name, "k%s", e->name);
	return kproc(name, netproc, e->ctlr) != nil ? 0 : -1;
}

void
virtionetprobe(Pcidev *p)
{
	uvlong f;
	Block *b;
	Vdev *d;
	Vnet *v;
	int i;

	if((d = vdevopen(p, Typenet)) == nil)
		return;
	v = malloc(sizeof *v);
	if(v == nil){
		vdevfail(d);
		return;
	}
	f = vdevfeatures(d) & (1ULL<<Fversion1 | 1ULL<<Fmac | 1ULL<<Fstatus);
	v->features = f;
	v->d = d;
	v->ether.ctlr = v;
	v->ether.start = start;
	v->ether.transmit = transmit;
	v->ether.link = 1;
	kstrcpy(v->ether.model, "virtio-net", sizeof v->ether.model);
	if(f & 1ULL<<Fmac){
		for(i = 0; i < Eaddrlen; i++)
			v->ether.ea[i] = vdevcfg8(d, Mac + i);
	}else{
		/* 5.1.5: it's for the driver to make one: locally administered, and nobody's group */
		randomread(v->ether.ea, Eaddrlen);
		v->ether.ea[0] = (v->ether.ea[0] & ~1) | 2;
	}
	if(vdevstart(d, f, Nvq, Qsize, "virtio-net") < 0){
		print("torch: virtio-net: the device refused to start\n");
		return;			/* v stays: its name may be an interrupt's now */
	}
	status(v);
	for(i = 0; i < Qsize; i++){
		if((b = blockalloc(Rxlen)) == nil)
			break;
		giverx(v, i, b);
	}
	if(i == 0 || etheradd(&v->ether) < 0){
		vdevfail(d);
		return;
	}
	vqkick(&d->vq[Qrx]);
	p->driver = v->ether.name;
}
