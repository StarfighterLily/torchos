#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "virtio.h"

/*
 * virtio-blk (Virtual I/O Device Version 1.2, OASIS, 5.2): QEMU's disks,
 * sdV0, sdV1... in #S. A request is a chain of three: a header saying what
 * and where, the data, and a byte the device writes its answer in. One
 * request at a time on a disk's one queue (#S's lock sees to that).
 *
 * With VIRTIO_BLK_F_FLUSH a write that's answered may still be in the
 * device's cache, until a flush after it is answered; a device without it
 * writes through (5.2.6.2).
 */

enum {
	Typeblk	= 2,

	/* feature bits (5.2.3) */
	Fro	= 5,
	Fblksize = 6,
	Fflush	= 9,

	/* the configuration (5.2.4) */
	Capacity = 0,		/* in 512-byte sectors, whatever the block size */
	Blksize	= 20,

	/* a request's type and status (5.2.6) */
	Rin	= 0,
	Rout	= 1,
	Rflush	= 4,
	Sok	= 0,

	Qsize	= 4,		/* descriptors in the queue: one chain of three, as a power of two */
};

typedef struct Req Req;
struct Req {
	u32	type;
	u32	reserved;
	u64	sector;
	u8	status;		/* the device's answer: not part of the header the device reads */
};

typedef struct Vblk Vblk;
struct Vblk {
	SDunit	unit;
	Vdev	*d;
	Req	*req;		/* malloc'd, so in memory the device can reach */
};

/* a request of this type, with len bytes of data unless buf is nil */
static void
request(Vblk *v, int type, uvlong sector, void *buf, u32 len)
{
	Vdesc c[3];
	Vq *q;
	int n;

	q = &v->d->vq[0];
	v->req->type = type;
	v->req->reserved = 0;
	v->req->sector = sector;
	v->req->status = 0xff;
	n = 0;
	c[n++] = (Vdesc){PADDR(v->req), 16, 0, 0};
	if(buf != nil)
		c[n++] = (Vdesc){PADDR(buf), len, type == Rin ? Dwrite : 0, 0};
	c[n++] = (Vdesc){PADDR(&v->req->status), 1, Dwrite, 0};
	vqput(q, c, n);
	vqwait(q);
	if(v->req->status != Sok)
		error(Eio);
}

static void
vblkbio(SDunit *u, int write, void *buf, u32 nsec, uvlong sec)
{
	request(u->ctlr, write ? Rout : Rin, sec * (u->secsize / 512), buf, nsec * u->secsize);
}

static void
vblkflush(SDunit *u)
{
	request(u->ctlr, Rflush, 0, nil, 0);	/* its sector is 0 (5.2.6.1) */
}

void
virtioblkprobe(Pcidev *p)
{
	static int nunit;
	uvlong f;
	Vdev *d;
	Vblk *v;
	u32 bs;

	if((d = vdevopen(p, Typeblk)) == nil)
		return;
	v = malloc(sizeof *v);
	if(v == nil || (v->req = malloc(sizeof *v->req)) == nil){
		free(v);
		vdevfail(d);
		return;
	}
	snprint(v->unit.name, sizeof v->unit.name, "sdV%d", nunit);
	f = vdevfeatures(d) & (1ULL<<Fversion1 | 1ULL<<Fro | 1ULL<<Fblksize | 1ULL<<Fflush);
	if(vdevstart(d, f, 1, Qsize, v->unit.name) < 0){
		/* v stays: its name may be an interrupt's now */
		print("torch: %s: the device refused to start\n", v->unit.name);
		return;
	}
	v->d = d;
	kstrcpy(v->unit.model, "virtio-blk", sizeof v->unit.model);
	v->unit.secsize = 512;
	bs = vdevcfg32(d, Blksize);
	if((f & 1ULL<<Fblksize) && bs >= 512 && bs <= 4096 && (bs & (bs-1)) == 0)
		v->unit.secsize = bs;
	v->unit.sectors = vdevcfg64(d, Capacity) / (v->unit.secsize / 512);
	v->unit.rdonly = (f & 1ULL<<Fro) != 0;
	v->unit.bio = vblkbio;
	if(f & 1ULL<<Fflush)
		v->unit.flush = vblkflush;
	v->unit.ctlr = v;
	if(sdadd(&v->unit) < 0){
		vdevfail(d);
		return;
	}
	p->driver = v->unit.name;
	nunit++;
}
