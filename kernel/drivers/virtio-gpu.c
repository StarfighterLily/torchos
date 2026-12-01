#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "virtio.h"

/*
 * virtio-gpu (Virtual I/O Device Version 1.2, OASIS, 5.7), in two
 * dimensions: QEMU's display when it's given -vga virtio. The screen is
 * ordinary memory of ours; the device has a copy (a "resource"), which it
 * shows, and is told which rectangle of ours to copy and to show. A
 * kernel process tells it, of whatever has been drawn since it last did
 * (gpuflush), so a burst of drawing costs a command or two.
 *
 * Every command is a request and an answer on the control queue, one at a
 * time (g.l). At boot there are no processes, and at a panic there won't
 * be again: then the answer is spun for.
 */

enum {
	Typegpu	= 16,

	/* 5.7.6.7: commands, and answers from Okfirst to Oklast for the good ones */
	Cgetinfo = 0x0100,
	Ccreate2d = 0x0101,
	Cunref	= 0x0102,
	Cscanout = 0x0103,
	Cflush	= 0x0104,
	Ctransfer = 0x0105,
	Cattach	= 0x0106,
	Okfirst	= 0x1100,
	Oklast	= 0x11ff,
	Okinfo	= 0x1101,

	Fmtbgrx	= 2,		/* 5.7.6.8: bytes blue, green, red, nothing: x8r8g8b8 as a 32-bit word */

	Nscanout = 16,
	Nvq	= 2,		/* control, and the cursor's, which isn't used */
	Qsize	= 16,
	Spinms	= 500,		/* a command spun for */
	Bufsize	= 1024,

	Blockorder = 10,	/* the page allocator's largest: 4 MB */
	Ntry	= 16,		/* of them looked through for a run */
	Maxrun	= 12,		/* the longest there's any use in looking for */
	Maxside	= 8192,
	Minside	= 64,
};

#define Blocksize (PGSIZE << Blockorder)

typedef struct Hdr Hdr;
struct Hdr {
	u32	type;
	u32	flags;
	u64	fence;
	u32	ctx;
	u32	pad;
};

typedef struct Grect Grect;
struct Grect {
	u32	x, y, w, h;
};

/* every command we send, after the header */
typedef struct Cmd Cmd;
struct Cmd {
	Hdr	h;
	union {
		struct {
			u32	id, format, w, h;
		} create;
		struct {
			u32	id, pad;
		} unref;
		struct {
			Grect	r;
			u32	scanout, id;
		} scanout;
		struct {
			Grect	r;
			u32	id, pad;
		} flush;
		struct {
			Grect	r;
			u64	off;
			u32	id, pad;
		} transfer;
		struct {
			u32	id, n;
			u64	addr;
			u32	len, pad;
		} attach;
	};
};

typedef struct Info Info;
struct Info {
	Hdr	h;
	struct {
		Grect	r;
		u32	enabled, flags;
	} mode[Nscanout];
};

/* the screen's memory: n adjacent blocks of the page allocator's */
typedef struct Mem Mem;
struct Mem {
	Page	*p[Ntry];
	int	n;
	uintptr	pa;
};

static struct {
	Vdev	*d;
	QLock	l;		/* the control queue */
	int	busy;		/* a command is on it */
	int	sync;		/* the machine's end: spin */
	Cmd	*cmd;
	uchar	*reply;
	Mem	mem, old;	/* old: the console may still draw there (mode) */
	u32	id;		/* the resource that is the screen */
	int	w, h;

	Lock	dl;
	int	x0, y0, x1, y1;	/* drawn and not told of: x1 0 for none */
	Rendez	r;
} g;

/* send the first len bytes of g.cmd, and wait for an answer of up to rlen: 0, or -1 if it isn't a good one */
static int
docmd(int type, u32 len, u32 rlen)
{
	Vdesc c[2];
	Vq *q;
	u64 start;
	u32 n;
	int r;

	q = &g.d->vq[0];
	if(g.d->failed)
		return -1;
	g.cmd->h = (Hdr){.type = type};
	memset(g.reply, 0, rlen);
	c[0] = (Vdesc){PADDR(g.cmd), len, 0, 0};
	c[1] = (Vdesc){PADDR(g.reply), rlen, Dwrite, 0};
	if(up == nil || g.sync){
		start = archns();
		vqput(q, c, 2);
		while(!vqready(q)){
			archpause();
			if(archns() - start > Spinms*1000000ULL)
				return -1;
		}
		vqget(q, &n);
	}else{
		if(waserror()){
			g.busy = 0;
			return -1;
		}
		g.busy = 1;
		vqput(q, c, 2);
		vqwait(q);
		g.busy = 0;
		poperror();
	}
	r = ((Hdr*)g.reply)->type;
	return r >= Okfirst && r <= Oklast ? 0 : -1;
}

/*
 * The machine's end: from here on answers are spun for. A command that was
 * on its way, whose process won't be back for it, is waited for first,
 * before anything is written where it is; or, if its CPU was stopped before
 * it had told the device, for as long as a command may take.
 */
static void
atend(void)
{
	u64 start;
	u32 n;

	if(g.sync)
		return;
	g.sync = 1;
	start = archns();
	while(g.busy && !vqready(&g.d->vq[0]) && archns() - start < Spinms*1000000ULL)
		archpause();
	while(vqget(&g.d->vq[0], &n) >= 0)
		;
	g.busy = 0;
}

#define CMD(type, field) docmd(type, sizeof(Hdr) + sizeof g.cmd->field, sizeof(Hdr))

static void
memfree(Mem *mm)
{
	for(int i = 0; i < mm->n; i++)
		pagefree(mm->p[i]);
	uncommit((usize)mm->n << Blockorder);
	mm->n = 0;
}

/* size bytes one after another: the allocator's largest blocks are 4 MB, so a run of them is looked for */
static int
memalloc(Mem *mm, usize size)
{
	Page *p[Ntry], *t;
	int n, want, at, run;

	want = (size + Blocksize - 1) / Blocksize;
	mm->n = 0;
	/* it's promised first: what's looked through is given back, but what's kept was nobody else's */
	if(want > Maxrun || commit((usize)Ntry << Blockorder) < 0)
		return -1;
	at = -1;
	for(n = 0; n < Ntry && at < 0; n++){
		if((t = pagealloc(Blockorder, Okernel)) == nil)
			break;
		/* kept in order of address */
		for(run = n; run > 0 && pagepa(p[run-1]) > pagepa(t); run--)
			p[run] = p[run-1];
		p[run] = t;
		for(int i = 0; i <= n && at < 0; i++){
			for(run = 1; i + run <= n && run < want && pagepa(p[i+run]) == pagepa(p[i]) + run*Blocksize; run++)
				;
			if(run >= want)
				at = i;
		}
	}
	for(int i = 0; i < n; i++)
		if(at >= 0 && i >= at && i < at + want)
			mm->p[mm->n++] = p[i];
		else
			pagefree(p[i]);
	uncommit((usize)(Ntry - (at >= 0 ? want : 0)) << Blockorder);
	if(at < 0)
		return -1;
	mm->pa = pagepa(mm->p[0]);
	memset(KADDR(mm->pa), 0, want * Blocksize);
	return 0;
}

/* a resource of w by h, its memory ours, shown: 0, or -1 with the screen as it was. g.l is held, or it's boot */
static int
show(int w, int h)
{
	Mem mem;
	u32 id;

	if(memalloc(&mem, (usize)w * h * 4) < 0)
		return -1;
	id = g.id + 1;
	g.cmd->create.id = id;
	g.cmd->create.format = Fmtbgrx;
	g.cmd->create.w = w;
	g.cmd->create.h = h;
	if(CMD(Ccreate2d, create) < 0){
		memfree(&mem);
		return -1;
	}
	g.cmd->attach.id = id;
	g.cmd->attach.n = 1;
	g.cmd->attach.addr = mem.pa;
	g.cmd->attach.len = (u32)w * h * 4;
	g.cmd->attach.pad = 0;
	if(CMD(Cattach, attach) < 0)
		goto undo;
	g.cmd->scanout.r = (Grect){0, 0, w, h};
	g.cmd->scanout.scanout = 0;
	g.cmd->scanout.id = id;
	if(CMD(Cscanout, scanout) < 0)
		goto undo;
	if(g.id != 0){
		g.cmd->unref.id = g.id;
		g.cmd->unref.pad = 0;
		CMD(Cunref, unref);
	}
	memfree(&g.old);
	g.old = g.mem;
	g.mem = mem;
	g.id = id;
	ilock(&g.dl);
	g.w = w;
	g.h = h;
	g.x1 = 0;
	iunlock(&g.dl);
	return 0;

undo:
	g.cmd->unref.id = id;
	g.cmd->unref.pad = 0;
	CMD(Cunref, unref);
	if(!g.d->failed)
		memfree(&mem);		/* else the device may have it yet */
	return -1;
}

static void
fbinfo(Fbinfo *fb)
{
	fb->pa = g.mem.pa;
	fb->va = KADDR(g.mem.pa);
	fb->width = g.w;
	fb->height = g.h;
	fb->stride = g.w * 4;
	fb->bpp = 32;
	fb->rsize = fb->gsize = fb->bsize = 8;
	fb->rshift = 16;
	fb->gshift = 8;
	fb->bshift = 0;
}

static char*
mode(int w, int h, int bpp, Fbinfo *fb)
{
	int r;

	if(bpp != 32)
		return "only modes of 32 bits a pixel";
	if(w < Minside || h < Minside || w > Maxside || h > Maxside)
		return "no such mode";
	qlock(&g.l);
	r = show(w, h);
	qunlock(&g.l);
	if(r < 0)
		return "the display refused that mode";
	fbinfo(fb);
	return nil;
}

/* at the machine's end the flush came first, and g.sync is set */
static void
gpublank(int on)
{
	if(up != nil && !g.sync)
		qlock(&g.l);
	g.cmd->scanout.r = (Grect){0, 0, g.w, g.h};
	g.cmd->scanout.scanout = 0;
	g.cmd->scanout.id = on ? 0 : g.id;
	CMD(Cscanout, scanout);
	if(up != nil && !g.sync)
		qunlock(&g.l);
}

/* what's been drawn, taken: 0 if nothing has */
static int
drawn(Grect *r)
{
	int some;

	ilock(&g.dl);
	some = g.x1 > 0;
	*r = (Grect){g.x0, g.y0, g.x1 - g.x0, g.y1 - g.y0};
	g.x1 = 0;
	iunlock(&g.dl);
	return some;
}

static void
tell(Grect *r)
{
	g.cmd->transfer.r = *r;
	g.cmd->transfer.off = ((u64)r->y * g.w + r->x) * 4;
	g.cmd->transfer.id = g.id;
	g.cmd->transfer.pad = 0;
	if(CMD(Ctransfer, transfer) < 0)
		return;
	g.cmd->flush.r = *r;
	g.cmd->flush.id = g.id;
	g.cmd->flush.pad = 0;
	CMD(Cflush, flush);
}

/*
 * Called with interrupts off too, under the console's lock. At the
 * machine's end no lock of ours is taken, since a CPU that has been
 * stopped may have it, and all of it is told.
 */
static void
gpuflush(int x, int y, int w, int h, int now)
{
	Grect r;
	int x1, y1;

	if(now){
		atend();
		r = (Grect){0, 0, g.w, g.h};
		tell(&r);
		return;
	}
	ilock(&g.dl);
	x1 = x + w > g.w ? g.w : x + w;
	y1 = y + h > g.h ? g.h : y + h;
	if(x < 0)
		x = 0;
	if(y < 0)
		y = 0;
	if(x < x1 && y < y1){
		if(g.x1 == 0){
			g.x0 = x;
			g.y0 = y;
			g.x1 = x1;
			g.y1 = y1;
		}else{
			g.x0 = x < g.x0 ? x : g.x0;
			g.y0 = y < g.y0 ? y : g.y0;
			g.x1 = x1 > g.x1 ? x1 : g.x1;
			g.y1 = y1 > g.y1 ? y1 : g.y1;
		}
	}
	iunlock(&g.dl);
	wakeup(&g.r);
}

static int
anydrawn(void *v)
{
	USED(v);
	return g.x1 > 0;
}

static void
gpuproc(void *v)
{
	Grect r;

	USED(v);
	bigunlock();
	for(;;){
		tsleepkeep(&g.r, anydrawn, nil, 1000);
		qlock(&g.l);
		if(!g.sync && drawn(&r))
			tell(&r);
		qunlock(&g.l);
	}
}

void
virtiogpuprobe(Pcidev *p)
{
	Fbinfo fb;
	Fbroom *rm;
	Info *info;
	Vdev *d;
	int w, h;

	if(g.d != nil || (d = vdevopen(p, Typegpu)) == nil)
		return;
	g.cmd = malloc(Bufsize);
	g.reply = malloc(Bufsize);
	if(g.cmd == nil || g.reply == nil){
		vdevfail(d);
		return;
	}
	if(vdevstart(d, 1ULL<<Fversion1, Nvq, Qsize, "vgpu") < 0){
		print("torch: virtio-gpu: the device refused to start\n");
		return;
	}
	g.d = d;
	if(docmd(Cgetinfo, sizeof(Hdr), sizeof(Info)) < 0)
		goto fail;
	info = (Info*)g.reply;
	if(info->h.type != Okinfo || !info->mode[0].enabled || info->mode[0].r.w < Minside || info->mode[0].r.h < Minside
	|| info->mode[0].r.w > Maxside || info->mode[0].r.h > Maxside)
		goto fail;
	w = info->mode[0].r.w;
	h = info->mode[0].r.h;
	/* the process, which waits for something to tell, and the console's memory first: then the screen is ours */
	if((rm = fbroom(w, h)) == nil)
		goto fail;
	if(kproc("vgpu", gpuproc, nil) == nil || show(w, h) < 0){
		fbroomfree(rm);
		goto fail;
	}
	fbinfo(&fb);
	fbnewmode(&fb, rm);
	screen.driver = "virtio-gpu";
	screen.ram = 1;
	screen.mode = mode;
	screen.blank = gpublank;
	screen.flush = gpuflush;
	p->driver = "virtio-gpu";
	gpuflush(0, 0, g.w, g.h, 0);
	print("torch: virtio-gpu: %dx%d\n", g.w, g.h);
	return;

fail:
	/* with what the firmware left, if it did */
	print("torch: virtio-gpu: the display wouldn't start\n");
	vdevfail(d);
}
