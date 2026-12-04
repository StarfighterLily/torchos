#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "fns.h"

/*
 * PCI configuration space on AArch64 machines (docs/platforms.md, "AArch64:
 * the device tree"): the ECAM window of the device tree's
 * pci-host-ecam-generic node (the Devicetree binding
 * "pci/host-generic-pci"), a bus mapped the first time it's touched as on
 * x86-64; and its legacy interrupts by the node's interrupt-map (the
 * Open Firmware PCI bus binding's, "Interrupt Mapping" recommended
 * practice): each line a child's unit address and pin, masked by
 * interrupt-map-mask, then the GIC's phandle, unit address and interrupt.
 */

enum {
	Busbytes = 1*MB,
};

static int node = -1;
static u64 ecam;
static int busfirst, buslast;
static uchar *ecambus[256];

int
pciarchinit(void)
{
	u64 size;
	u32 *r;
	int len;

	node = dtfind("pci-host-ecam-generic", -1);
	if(node < 0 || dtreg(node, 0, &ecam, &size) < 0)
		return -1;
	busfirst = 0;
	buslast = size / Busbytes - 1;
	if((r = dtprop(node, "bus-range", &len)) != nil && len == 8){
		busfirst = be32(r);
		buslast = be32(r + 1);
	}
	if(buslast > 255)
		buslast = 255;
	/* the window is the first bus's; a walk from bus 0 needs it to be bus 0 */
	if(busfirst != 0)
		return -1;
	print("torch: pci: ecam at %#llx, buses %d to %d\n", ecam, busfirst, buslast);
	return 1;
}

static uchar*
ecamfn(u32 bdf)
{
	int bus;

	bus = bdf >> 8;
	if(node < 0 || bus < busfirst || bus > buslast)
		return nil;
	if(ecambus[bus] == nil)
		ecambus[bus] = vmap(ecam + (u64)(bus - busfirst) * Busbytes, Busbytes);
	if(ecambus[bus] == nil)
		return nil;
	return ecambus[bus] + (bdf & 0xff) * 4096;
}

static int
cfgok(int off, int width)
{
	return (width == 1 || width == 2 || width == 4) && off >= 0 && off + width <= 4096 && (off & (width-1)) == 0;
}

u32
pcicfgr(u32 bdf, int off, int width)
{
	uchar *p;

	p = ecamfn(bdf);
	if(p == nil || !cfgok(off, width))
		return width >= 4 ? ~0u : (1u << 8*width) - 1;
	switch(width){
	case 1:
		return *(volatile u8*)(p + off);
	case 2:
		return *(volatile u16*)(p + off);
	}
	return *(volatile u32*)(p + off);
}

void
pcicfgw(u32 bdf, int off, int width, u32 v)
{
	uchar *p;

	p = ecamfn(bdf);
	if(p == nil || !cfgok(off, width))
		return;
	switch(width){
	case 1:
		*(volatile u8*)(p + off) = v;
		break;
	case 2:
		*(volatile u16*)(p + off) = v;
		break;
	default:
		*(volatile u32*)(p + off) = v;
	}
}

/* pin 0 is INTA#: the GIC interrupt it's wired to by the interrupt map */
static int
pciintid(u32 bdf, int pin, int *level)
{
	u32 *map, *mask, want[4], *e, *gic;
	int len, masklen, n, gac, gic_node;

	map = dtprop(node, "interrupt-map", &len);
	mask = dtprop(node, "interrupt-map-mask", &masklen);
	if(map == nil || mask == nil || masklen != 16)
		return -1;
	want[0] = bdf << 8 & be32(mask);
	want[1] = 0;
	want[2] = 0;
	want[3] = (pin + 1) & be32(mask + 3);
	n = len / 4;
	for(e = map; e + 5 <= map + n; ){
		gic_node = dtphandle(be32(e + 4));
		if(gic_node < 0)
			return -1;
		gac = dtpropu32(gic_node, "#address-cells", 0);
		gic = e + 5 + gac;
		if(gic + 3 > map + n)
			return -1;
		if((be32(e) & be32(mask)) == want[0] && (be32(e + 3) & be32(mask + 3)) == want[3]){
			*level = (be32(gic + 2) & 0xc) != 0;
			return be32(gic) == 1 ? be32(gic + 1) + 16 : be32(gic + 1) + 32;
		}
		e = gic + 3;
	}
	return -1;
}

int
archpciline(Pcidev *p, int pin, void (*f)(Ureg*, void*), void *arg, char *name)
{
	int id, level;

	if(node < 0 || (id = pciintid(p->bdf, pin, &level)) < 0)
		return -1;
	if(vectorenable(id, f, arg, name) < 0)
		return -1;
	return gicenable(id, level, 0);
}
