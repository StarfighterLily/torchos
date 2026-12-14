#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "virtio.h"

/*
 * The virtio core: a virtio device on PCI (Virtual I/O Device Version 1.2,
 * OASIS, 4.1), found through the vendor capabilities that say where in its
 * BARs each part of it is, brought up in the order 3.1.1 gives, and its
 * split virtqueues (2.7). An interrupt only wakes whoever waits on each queue;
 * with no MSI-X the waiter polls instead.
 *
 * Every number the device sees is little-endian, as the CPUs Torch runs on
 * are. The rings are in ordinary memory, which the device reads and writes
 * coherently on the machines here (QEMU's virt says dma-coherent); coherence()
 * orders our writes to them before telling it.
 */

enum {
	Vid	= 0x1af4,
	Subsys	= 0x2e,		/* configuration space: the subsystem's device number, the type on a transitional device */

	/* 4.1.4: the capabilities */
	Capvendor = 0x09,
	Cfgcommon = 1,
	Cfgnotify = 2,
	Cfgdevice = 4,

	/* 4.1.4.3: the common configuration */
	Dfsel	= 0x00,
	Dfeat	= 0x04,
	Gfsel	= 0x08,
	Gfeat	= 0x0c,
	Msixcfg	= 0x10,
	Nqueue	= 0x12,
	Status	= 0x14,
	Cfggen	= 0x15,
	Qsel	= 0x16,
	Qsize	= 0x18,
	Qmsix	= 0x1a,
	Qenable	= 0x1c,
	Qnotoff	= 0x1e,
	Qdesc	= 0x20,
	Qdriver	= 0x28,
	Qdevice	= 0x30,
	Commonlen = 0x38,

	Novector = 0xffff,

	/* 2.1: the device status */
	Sack	= 1,
	Sdriver	= 2,
	Sdriverok = 4,
	Sfeatok	= 8,
	Sfailed	= 128,

	Waitms	= 30*1000,	/* a request the device hasn't answered by then never will be */
	Resetms	= 1000,		/* and a reset */

	/* PCI's: the status register says there are capabilities, and where the first is */
	Pcistatus = 0x06,
	Statcaps = 1<<4,
	Pcicapptr = 0x34,

	Anointr	= 1,		/* the available ring's flags: don't interrupt (2.7.7) */
	Unonotify = 1,		/* the used ring's: don't notify (2.7.10) */
};

static char Evirtio[] = "virtio device failed";

static u8
r8(volatile u8 *p, int off)
{
	return p[off];
}

static u16
r16(volatile u8 *p, int off)
{
	return *(volatile u16*)(p + off);
}

static u32
r32(volatile u8 *p, int off)
{
	return *(volatile u32*)(p + off);
}

static void
w8(volatile u8 *p, int off, u8 v)
{
	p[off] = v;
}

static void
w16(volatile u8 *p, int off, u16 v)
{
	*(volatile u16*)(p + off) = v;
}

static void
w32(volatile u8 *p, int off, u32 v)
{
	*(volatile u32*)(p + off) = v;
}

/* a 64-bit field, as two 32-bit writes, the low half first (4.1.3.1) */
static void
w64(volatile u8 *p, int off, u64 v)
{
	w32(p, off, v);
	w32(p, off+4, v >> 32);
}

/*
 * Where the vendor capability of type cfg says that part of the device is,
 * mapped; *len its length, and for the notification area its multiplier.
 * nil if it has none, or it's outside a memory BAR that's been placed.
 */
static volatile u8*
vcap(Pcidev *p, int cfg, u32 *len, u32 *mul)
{
	u32 bdf, off, n;
	int c, bar, i;

	bdf = p->bdf;
	if((pcicfgr(bdf, Pcistatus, 2) & Statcaps) == 0)
		return nil;
	c = pcicfgr(bdf, Pcicapptr, 1);
	for(i = 0; i < 48 && c >= 0x40; i++, c = pcicfgr(bdf, c+1, 1)){
		c &= ~3;
		if(pcicfgr(bdf, c, 1) != Capvendor || pcicfgr(bdf, c+3, 1) != (u32)cfg ||
		   pcicfgr(bdf, c+2, 1) < (mul != nil ? 20u : 16u))
			continue;
		bar = pcicfgr(bdf, c+4, 1);
		off = pcicfgr(bdf, c+8, 4);
		n = pcicfgr(bdf, c+12, 4);
		if(bar > 5 || p->mem[bar].io || p->mem[bar].bar == 0 || n == 0 || (u64)off + n > p->mem[bar].size)
			continue;	/* 4.1.4.1: one the driver can't use is ignored */
		if(mul != nil)
			*mul = pcicfgr(bdf, c+16, 4);
		*len = n;
		return vmap(p->mem[bar].bar + off, n);
	}
	return nil;
}

/* the virtio device type of p, or -1 if it isn't a virtio device (4.1.2) */
static int
vtype(Pcidev *p)
{
	if(p->vid != Vid)
		return -1;
	if(p->did >= 0x1040 && p->did <= 0x107f)
		return p->did - 0x1040;
	if(p->did >= 0x1000 && p->did <= 0x103f)
		return pcicfgr(p->bdf, Subsys, 2);
	return -1;
}

/*
 * Reset d: only once its status reads 0 again has it stopped using the
 * rings and buffers it was given (4.1.4.3.2). Spun for, since this is
 * done at boot before there are processes too; -1 if it never does.
 */
static int
vreset(Vdev *d)
{
	u64 start;

	w8(d->common, Status, 0);
	start = archns();
	while(r8(d->common, Status) != 0)
		if(archns() - start > (u64)Resetms*1000000)
			return -1;
	return 0;
}

static void
vsay(Pcidev *p, char *what)
{
	print("torch: virtio %d.%d.%d: %s\n", p->bdf >> 8, (p->bdf >> 3) & 31, p->bdf & 7, what);
}

/*
 * p as a virtio device of the type given, reset and told a driver has
 * found it (3.1.1, steps 1 to 3), and let be a bus master; nil if it
 * isn't one, speaks only the legacy interface, won't reset, or there's
 * no memory. What was mapped stays mapped when it fails: a few pages,
 * once, for a device nothing can drive.
 */
Vdev*
vdevopen(Pcidev *p, int type)
{
	Vdev *d;
	u32 len, notifylen, devlen;

	if(vtype(p) != type)
		return nil;
	d = malloc(sizeof *d);
	if(d == nil)
		return nil;
	d->pci = p;
	d->type = type;
	len = notifylen = devlen = 0;
	pcienable(p);
	d->common = vcap(p, Cfgcommon, &len, nil);
	if(d->common != nil && len < Commonlen){
		vunmap((void*)d->common, len);
		d->common = nil;
	}
	d->notify = vcap(p, Cfgnotify, &notifylen, &d->notifymul);
	d->dev = vcap(p, Cfgdevice, &devlen, nil);
	if(d->common == nil || d->notify == nil){
		vsay(p, "no modern interface");
		free(d);
		return nil;
	}
	d->notifylen = notifylen;
	d->devlen = devlen;
	if(vreset(d) < 0){
		vsay(p, "it won't reset");
		pcimaster(p, 0);
		free(d);
		return nil;
	}
	pcimaster(p, 1);
	w8(d->common, Status, Sack);
	w8(d->common, Status, Sack|Sdriver);
	return d;
}

uvlong
vdevfeatures(Vdev *d)
{
	uvlong f;

	w32(d->common, Dfsel, 1);
	f = (uvlong)r32(d->common, Dfeat) << 32;
	w32(d->common, Dfsel, 0);
	return f | r32(d->common, Dfeat);
}

/*
 * The device's own configuration: 8 or 32 bits at off, or 64 read again until
 * its generation says no change came between the halves (4.1.4.3.1). 0
 * outside it.
 */
u8
vdevcfg8(Vdev *d, int off)
{
	if(d->dev == nil || off < 0 || (u32)off >= d->devlen)
		return 0;
	return r8(d->dev, off);
}

void
vdevcfgw8(Vdev *d, int off, u8 v)
{
	if(d->dev != nil && off >= 0 && (u32)off < d->devlen)
		w8(d->dev, off, v);
}

u32
vdevcfg32(Vdev *d, int off)
{
	if(d->dev == nil || off < 0 || (u32)off + 4 > d->devlen)
		return 0;
	return r32(d->dev, off);
}

u64
vdevcfg64(Vdev *d, int off)
{
	u64 v;
	u8 gen;

	do{
		gen = r8(d->common, Cfggen);
		v = vdevcfg32(d, off) | (u64)vdevcfg32(d, off+4) << 32;
	}while(r8(d->common, Cfggen) != gen);
	return v;
}

/*
 * The driver gives up on d. It stops being a bus master first, so that
 * whether or not it resets it can't write into the buffers it was given
 * once they're freed; then it's reset and told it failed.
 */
void
vdevfail(Vdev *d)
{
	d->failed = 1;
	pcimaster(d->pci, 0);
	vreset(d);
	w8(d->common, Status, Sfailed);
}

static void
vintr(Ureg *u, void *arg)
{
	Vdev *d;
	int i;

	USED(u);
	d = arg;
	for(i = 0; i < d->nvq; i++)
		wakeup(&d->vq[i].r);
}

/* queue i, of size descriptors: its rings allocated and given to the device; -1 if it can't be */
static int
vqinit(Vdev *d, int i, int size)
{
	Vq *q;
	u64 off;

	q = &d->vq[i];
	q->dev = d;
	q->idx = i;
	w16(d->common, Qsel, i);
	if(r16(d->common, Qsize) < size)
		return -1;
	q->size = size;
	q->desc = malloc(16*size);
	q->avail = malloc(2*(3 + size));
	q->used = malloc(4 + 8*size + 2);
	if(q->desc == nil || q->avail == nil || q->used == nil)
		return -1;
	w16(d->common, Qsize, size);
	w64(d->common, Qdesc, PADDR(q->desc));
	w64(d->common, Qdriver, PADDR(q->avail));
	w64(d->common, Qdevice, PADDR(q->used));
	if(d->intr){
		w16(d->common, Qmsix, 0);
		if(r16(d->common, Qmsix) == Novector)
			d->intr = 0;		/* 4.1.5.1.2: it couldn't use the vector; poll */
	}
	off = (u64)r16(d->common, Qnotoff) * d->notifymul;
	if(off + 2 > d->notifylen)
		return -1;
	q->notify = (volatile u16*)(d->notify + off);
	w16(d->common, Qenable, 1);
	return 0;
}

/*
 * Agree on the features given (Fversion1 among them), set up nvq queues
 * of size descriptors each (a power of two: 2.7), and tell the device the
 * driver is ready (3.1.1, steps 4 to 8). -1, with the device given up on,
 * if it refuses the features or a queue can't be had. The rings already
 * given then stay allocated: not worth freeing for a device that failed.
 */
int
vdevstart(Vdev *d, uvlong features, int nvq, int size, char *name)
{
	int i;

	if((features & 1ULL<<Fversion1) == 0 || nvq < 1 || size < 1 || (size & (size-1)) != 0)
		goto fail;
	w32(d->common, Gfsel, 0);
	w32(d->common, Gfeat, features);
	w32(d->common, Gfsel, 1);
	w32(d->common, Gfeat, features >> 32);
	w8(d->common, Status, Sack|Sdriver|Sfeatok);
	if((r8(d->common, Status) & Sfeatok) == 0)
		goto fail;
	if(r16(d->common, Nqueue) < nvq || (d->vq = malloc(nvq * sizeof *d->vq)) == nil)
		goto fail;
	d->nvq = nvq;
	d->intr = pciintrenable(d->pci, vintr, d, name) == 0;
	if(d->intr)
		w16(d->common, Msixcfg, Novector);	/* nothing here wants to hear of configuration changes */
	for(i = 0; i < nvq; i++)
		if(vqinit(d, i, size) < 0)
			goto fail;
	if(!d->intr)
		for(i = 0; i < nvq; i++)
			d->vq[i].avail[0] = Anointr;	/* polled: there's nothing to take one */
	w8(d->common, Status, Sack|Sdriver|Sfeatok|Sdriverok);
	return 0;
fail:
	vdevfail(d);
	return -1;
}

/*
 * Give the device a chain of n descriptors (2.7.13). They go in the
 * table's first n places: one chain at a time, so nothing else is there.
 * The barriers put the writes to the rings before the device is told
 * (2.7.13.3.1), the uncached write to notify among them.
 */
void
vqput(Vq *q, Vdesc *chain, int n)
{
	u16 idx;
	int i;

	if(q->dev->failed)
		error(Evirtio);
	if(n > q->size)
		error("virtio: chain longer than its queue");
	for(i = 0; i < n; i++){
		q->desc[i] = chain[i];
		q->desc[i].flags &= ~Dnext;
		if(i+1 < n){
			q->desc[i].flags |= Dnext;
			q->desc[i].next = i+1;
		}
	}
	idx = q->avail[1];
	q->avail[2 + idx % q->size] = 0;
	coherence();
	q->avail[1] = idx + 1;
	coherence();
	*q->notify = q->idx;
}

static int
vqdone(void *a)
{
	Vq *q;

	q = a;
	return q->used[1] != q->lastused;
}

/*
 * Wait for the device to give the chain back; the bytes it wrote into it.
 * Neither a note nor kill cuts the wait short: the device has the
 * buffers, and the next chain would go where this one is. A device that
 * doesn't answer within Waitms is given up on (vdevfail), and error.
 */
u32
vqwait(Vq *q)
{
	volatile u32 *elem;
	u64 start;
	u32 len;

	start = archns();
	while(!vqdone(q)){
		if(q->dev->failed || archns() - start > (u64)Waitms*1000000){
			vdevfail(q->dev);
			error(Evirtio);
		}
		tsleepkeep(&q->r, vqdone, q, q->dev->intr ? 100 : 1);
	}
	coherence();	/* its idx before the element it counts */
	elem = (volatile u32*)(q->used + 2);
	len = elem[2*(q->lastused % q->size) + 1];
	q->lastused++;
	return len;
}

void
vqadd(Vq *q, int slot, u64 pa, u32 len, int flags)
{
	Vdesc d;

	d = (Vdesc){pa, len, flags, 0};
	vqaddchain(q, slot, &d, 1);
}

void
vqaddchain(Vq *q, int slot, Vdesc *chain, int n)
{
	u16 idx;
	int i;

	for(i = 0; i < n; i++){
		q->desc[slot+i] = chain[i];
		q->desc[slot+i].flags &= ~Dnext;
		q->desc[slot+i].next = 0;
		if(i+1 < n){
			q->desc[slot+i].flags |= Dnext;
			q->desc[slot+i].next = slot+i+1;
		}
	}
	idx = q->avail[1];
	q->avail[2 + idx % q->size] = slot;
	coherence();	/* the buffer and its place before the count (2.7.13.3.1) */
	q->avail[1] = idx + 1;
}

void
vqkick(Vq *q)
{
	coherence();
	if((q->used[0] & Unonotify) == 0)
		*q->notify = q->idx;
}

int
vqready(void *a)
{
	return vqdone(a);
}

int
vqget(Vq *q, u32 *len)
{
	volatile u32 *elem;
	u32 id;

	if(!vqdone(q))
		return -1;
	coherence();	/* its idx before the element it counts */
	elem = (volatile u32*)(q->used + 2);
	id = elem[2*(q->lastused % q->size)];
	*len = elem[2*(q->lastused % q->size) + 1];
	q->lastused++;
	return id < q->size ? (int)id : -1;	/* a device that makes no sense is one with no more */
}

/* only a hint either way (2.7.7): the device may already be on its way to one */
void
vqintr(Vq *q, int on)
{
	q->avail[0] = on && q->dev->intr ? 0 : Anointr;
	coherence();	/* before the caller's last look at the used ring */
}
