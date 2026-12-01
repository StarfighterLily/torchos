#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "io.h"

/*
 * The VGA of QEMU (-vga std) and VirtualBox, for changing the screen's
 * mode: the Bochs display interface, a register index at one port and the
 * register's value at the next (QEMU's docs/specs/standard-vga.rst and
 * hw/display/bochs-vbe.h; VirtualBox's DevVGA, which came from the same).
 * On those two machines only: the ports are nobody else's, and they are
 * looked at only if there is a PCI display of theirs whose memory is the
 * framebuffer the boot path left. Real hardware keeps the mode its firmware
 * set (D12).
 */

enum {
	Index	= 0x1ce,
	Data	= 0x1cf,

	/* the registers */
	Rid	= 0,
	Rxres	= 1,
	Ryres	= 2,
	Rbpp	= 3,
	Renable	= 4,
	Rbank	= 5,
	Rvirtw	= 6,
	Rvirth	= 7,
	Rxoff	= 8,
	Ryoff	= 9,

	Idlow	= 0xb0c0,	/* the versions there have been */
	Idhigh	= 0xb0c5,

	/* Renable */
	Enabled	= 0x01,
	Getcaps	= 0x02,		/* the resolution registers read as the most there can be */
	Lfb	= 0x40,		/* a linear framebuffer */

	/* blanking: the VGA's attribute controller (IBM VGA: index and data at one port, which one a flip-flop says) */
	Attr	= 0x3c0,
	Attrreset = 0x3da,	/* read: the next write to Attr is an index */
	Attron	= 0x20,		/* with the index: the screen shows the display, not the border's colour */

	Classdisplay = 3,
	Qemuvid	= 0x1234, Qemudid = 0x1111,
	Vboxvid	= 0x80ee, Vboxdid = 0xbeef,
	Vmwvid	= 0x15ad, Vmwdid = 0x0405,	/* VirtualBox's VMSVGA, which has the VGA too */
	Vgpuvid	= 0x1af4, Vgpudid = 0x1050,	/* QEMU's virtio-vga: the VGA, until virtio-gpu.c has it */

	Maxvram	= 64*MB,	/* mapped, at most */
	Minw	= 320,
	Minh	= 200,
};

static struct {
	u64	pa;
	usize	size;
	void	*va;
	int	maxw, maxh;
	char	name[KNAMELEN];
} b;

static u16
rd(int r)
{
	outw(Index, r);
	return inw(Data);
}

static void
wr(int r, u16 v)
{
	outw(Index, r);
	outw(Data, v);
}

static char*
mode(int w, int h, int bpp, Fbinfo *fb)
{
	int stride, enable, x, y, d;

	if(bpp != 32)
		return "only modes of 32 bits a pixel";
	if(w < Minw || h < Minh || w > b.maxw || h > b.maxh || w % 8 != 0)
		return "no such mode";
	if((usize)w * h * 4 > b.size)
		return "no room for that mode in the display's memory";
	x = rd(Rxres);
	y = rd(Ryres);
	d = rd(Rbpp);
	enable = rd(Renable);
	wr(Renable, 0);
	wr(Rxres, w);
	wr(Ryres, h);
	wr(Rbpp, bpp);
	wr(Renable, Enabled|Lfb);
	if(rd(Rxres) != w || rd(Ryres) != h || rd(Rbpp) != bpp){
		/* refused: as it was */
		wr(Renable, 0);
		wr(Rxres, x);
		wr(Ryres, y);
		wr(Rbpp, d);
		wr(Renable, enable);
		return "the display refused that mode";
	}
	wr(Rvirtw, w);
	wr(Rxoff, 0);
	wr(Ryoff, 0);
	stride = rd(Rvirtw) * 4;
	if(stride < w * 4 || (usize)stride * h > b.size)
		stride = w * 4;
	fb->va = b.va;
	fb->pa = b.pa;
	fb->width = w;
	fb->height = h;
	fb->stride = stride;
	fb->bpp = 32;
	fb->rsize = fb->gsize = fb->bsize = 8;
	fb->rshift = 16;
	fb->gshift = 8;
	fb->bshift = 0;
	return nil;
}

static void
blank(int on)
{
	inb(Attrreset);
	outb(Attr, on ? 0 : Attron);
}

void
bochsvgaprobe(Pcidev *p)
{
	Fbroom *rm;
	Fbinfo fb;
	int id, i, caps;

	if(p->ccrb != Classdisplay || screen.fb.va == nil || screen.mode != nil)
		return;
	if(!(p->vid == Qemuvid && p->did == Qemudid) && !(p->vid == Vboxvid && p->did == Vboxdid)
	&& !(p->vid == Vmwvid && p->did == Vmwdid) && !(p->vid == Vgpuvid && p->did == Vgpudid))
		return;
	for(i = 0; i < 6; i++)
		if(!p->mem[i].io && p->mem[i].bar != 0 && p->mem[i].bar == screen.fb.pa)
			break;
	if(i == 6)
		return;		/* the framebuffer isn't at the start of its memory: not this display's, or nothing we know */
	id = rd(Rid);
	if(id < Idlow || id > Idhigh)
		return;
	b.pa = p->mem[i].bar;
	b.size = p->mem[i].size;
	if(b.size > Maxvram)
		b.size = Maxvram;
	caps = rd(Renable);
	wr(Renable, caps | Getcaps);
	b.maxw = rd(Rxres);
	b.maxh = rd(Ryres);
	wr(Renable, caps);
	if((usize)screen.fb.stride * screen.fb.height > b.size || (rm = fbroom(screen.fb.width, screen.fb.height)) == nil)
		return;
	b.va = vmapcombine(b.pa, b.size);
	if(b.va == nil){
		fbroomfree(rm);
		return;
	}
	/* the same screen, at the address the modes to come will have */
	fb = screen.fb;
	fb.va = b.va;
	fbnewmode(&fb, rm);
	screen.driver = "bochs";
	screen.mode = mode;
	screen.blank = blank;
	p->driver = "bochs";
	print("torch: bochs: display interface %#x, %lu KB, up to %dx%d\n", id, (usize)(b.size/KB), b.maxw, b.maxh);
}
