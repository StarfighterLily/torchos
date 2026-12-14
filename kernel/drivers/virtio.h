/*
 * virtio.h: the virtio core (virtio.c), for the drivers of virtio devices
 * (virtio-blk.c). Virtual I/O Device (VIRTIO) Version 1.2, OASIS: the PCI
 * transport (4.1) and split virtqueues (2.7). Only "modern" devices, the
 * spec's version 1 and later: QEMU's are both modern and legacy, and only
 * the first is spoken here.
 */

typedef struct Vdev Vdev;
typedef struct Vq Vq;
typedef struct Vdesc Vdesc;

enum {
	/* feature bits common to every device (6) */
	Fversion1 = 32,

	/* a descriptor's flags (2.7.5) */
	Dnext	= 1,
	Dwrite	= 2,		/* the device writes this buffer */
};

/* a descriptor as the ring holds it (2.7.5): a buffer and the next in its chain */
struct Vdesc {
	u64	addr;
	u32	len;
	u16	flags;
	u16	next;
};

/*
 * One virtqueue. A driver puts a chain of buffers on it with vqput and
 * waits with vqwait for the device to give it back. One chain at a time
 * on a queue, for now: the driver keeps others off it until vqwait
 * returns (virtio-blk by #S's lock on the disk).
 *
 * Or (virtio-net) it gives the device many buffers, a descriptor each: the
 * slot, which the driver chooses among those the device hasn't got
 * (vqadd), and is told of as the device finishes with it (vqget); or a short
 * chain each, in the slots from its first on (vqaddchain: virtio-sound's
 * buffer and the status the device writes after it). None of
 * it waits, and the driver's own lock keeps a queue to one process at a
 * time. The two ways aren't mixed on one queue.
 */
struct Vq {
	Vdev	*dev;
	int	idx;
	u16	size;		/* descriptors */
	Vdesc	*desc;
	volatile u16 *avail;	/* flags, idx, ring[size], used_event */
	volatile u16 *used;	/* flags, idx, then {u32 id, u32 len}[size], avail_event */
	u16	lastused;	/* the used ring's idx as far as we've seen */
	volatile u16 *notify;	/* write the queue's index here to say there's work */
	Rendez	r;
};

struct Vdev {
	Pcidev	*pci;
	int	type;		/* the device type: 2 a block device (5) */
	volatile u8 *common;	/* the common configuration (4.1.4.3) */
	volatile u8 *dev;	/* the device's own configuration */
	u32	devlen;
	volatile u8 *notify;
	u32	notifylen;
	u32	notifymul;	/* bytes between queues' notification addresses */
	int	intr;		/* interrupts come (by MSI-X); else the queues are polled */
	int	failed;		/* the driver gave up on it: every request fails */
	Vq	*vq;
	int	nvq;
};

Vdev*	vdevopen(Pcidev*, int type);		/* nil if it isn't a modern virtio device of that type */
uvlong	vdevfeatures(Vdev*);			/* what the device offers */
u8	vdevcfg8(Vdev*, int off);		/* its own configuration; 0 outside it */
void	vdevcfgw8(Vdev*, int off, u8 v);
u32	vdevcfg32(Vdev*, int off);
u64	vdevcfg64(Vdev*, int off);
int	vdevstart(Vdev*, uvlong features, int nvq, int size, char *name);	/* agree, set up queues; -1 if refused */
void	vdevfail(Vdev*);			/* give up on the device: no more DMA, reset it, tell it */
void	vqput(Vq*, Vdesc *chain, int n);	/* give the device a chain of n descriptors; error if it failed */
u32	vqwait(Vq*);				/* wait for the device to give it back; the bytes it wrote */
void	vqadd(Vq*, int slot, u64 pa, u32 len, int flags);	/* give the device the buffer at pa; told of it by vqkick */
void	vqaddchain(Vq*, int slot, Vdesc *chain, int n);	/* the same, a chain of n in the slots from slot on */
void	vqkick(Vq*);				/* there are buffers it hasn't been told of */
int	vqget(Vq*, u32 *len);			/* a slot the device has finished with, and the bytes it wrote; -1 if there's none */
void	vqintr(Vq*, int on);			/* ask for an interrupt as buffers are finished with, or not to be */
int	vqready(void*);				/* has the device (the Vq) finished with any? For sleep */
