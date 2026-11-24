#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * PCI (docs/platforms.md, "PCI"): the functions on the buses, found once at
 * boot by walking from the first bus through the bridges, each with the
 * windows its BARs ask for measured, and listed in #P/pci. The architecture
 * reaches configuration space (pcicfgr and pcicfgw, archfns.h); everything
 * here is the same on any machine with PCI.
 *
 * Register offsets and bits are from the PCI Local Bus Specification 3.0,
 * 6.1 and 6.2 (the type 0 and type 1 headers) and 6.2.5.1 (BARs).
 *
 * Owed: drivers matched against their tables, as drivers come (N5, virtio
 * first); MSI and MSI-X.
 */

enum {
	Pcivid	= 0x00,
	Pcicmd	= 0x04,
	Pcistatus = 0x06,
	Pcirid	= 0x08,		/* revision, then programming interface, subclass, class */
	Pcihdr	= 0x0e,		/* header type; bit 7: the device has more than one function */
	Pcibar0	= 0x10,
	Pcisecbus = 0x19,	/* a bridge's: the bus behind it */
	Pcicapptr = 0x34,	/* the first capability */

	Cmdio	= 1<<0,		/* decode the I/O BARs */
	Cmdmem	= 1<<1,		/* decode the memory BARs */
	Statcaps = 1<<4,	/* the function has a capability list */

	/* PCI Express Base Specification 4.0, 7.5.3: the PCI Express capability, and its port types */
	Cappcie	= 0x10,
	Pcieroot = 4,
	Pciedown = 6,

	Barios	= 1<<0,		/* in a BAR: an I/O window */
	Bar64	= 2<<1,		/* a memory window whose address goes on in the next BAR */

	Hdrdev	= 0,
	Hdrbridge = 1,

	Maxdepth = 16,		/* bridges behind bridges: more is a loop in a broken machine's numbering */
	Linemax	= 40 + 6*40 + KNAMELEN,	/* a line of #P/pci, with its newline */
};

static int pciline(char*, int, Pcidev*);

Pcidev *pcilist;
int npci;
static int pciecam;

/* p's BARs: where each window is, and how big, by writing all ones and seeing which bits stick */
static void
pcibars(Pcidev *p, int nbar)
{
	u32 cmd, lo, mlo, hi, mhi;
	u64 bar, mask;
	int b, i;

	/*
	 * Nothing must be decoded at the address all ones makes, but a host
	 * bridge keeps decoding: on some chipsets that turns off memory itself
	 * (Linux's mmio_always_on). Its BARs, if it has any, are left alone.
	 */
	if(p->ccrb == 0x06 && p->ccru == 0x00)
		return;
	cmd = pcicfgr(p->bdf, Pcicmd, 2);
	if(cmd & (Cmdio|Cmdmem))
		pcicfgw(p->bdf, Pcicmd, 2, cmd & ~(Cmdio|Cmdmem));
	for(i = 0; i < nbar; i++){
		b = i;
		lo = pcicfgr(p->bdf, Pcibar0 + 4*b, 4);
		pcicfgw(p->bdf, Pcibar0 + 4*b, 4, ~0u);
		mlo = pcicfgr(p->bdf, Pcibar0 + 4*b, 4);
		pcicfgw(p->bdf, Pcibar0 + 4*b, 4, lo);
		if(lo & Barios){
			bar = lo & ~3u;
			mask = mlo & 0xfffcu;	/* the top 16 bits of an I/O BAR may be wired to zero */
		}else{
			bar = lo & ~0xfu;
			mask = mlo & ~0xfu;
			if((lo & 6) == Bar64 && b+1 < nbar){
				i++;		/* the next BAR is this one's top half */
				hi = pcicfgr(p->bdf, Pcibar0 + 4*i, 4);
				pcicfgw(p->bdf, Pcibar0 + 4*i, 4, ~0u);
				mhi = pcicfgr(p->bdf, Pcibar0 + 4*i, 4);
				pcicfgw(p->bdf, Pcibar0 + 4*i, 4, hi);
				bar |= (u64)hi << 32;
				mask |= (u64)mhi << 32;
			}
		}
		if(mask == 0)
			continue;	/* not a BAR the function has */
		p->mem[b].bar = bar;
		/* the lowest bit that stuck: top bits a device wires to zero (against the spec) don't make it huge */
		p->mem[b].size = mask & -mask;
		p->mem[b].io = (lo & Barios) != 0;
	}
	if(cmd & (Cmdio|Cmdmem))
		pcicfgw(p->bdf, Pcicmd, 2, cmd);
}

/* a Pcidev for the function at bdf, on the list in address order; nil if there's no memory */
static Pcidev*
pcinew(u32 bdf, int hdr)
{
	Pcidev *p, **l;
	u32 r;

	p = malloc(sizeof *p);
	if(p == nil)
		return nil;
	memset(p, 0, sizeof *p);
	p->bdf = bdf;
	p->vid = pcicfgr(bdf, Pcivid, 2);
	p->did = pcicfgr(bdf, Pcivid+2, 2);
	r = pcicfgr(bdf, Pcirid, 4);
	p->rid = r;
	p->ccrp = r >> 8;
	p->ccru = r >> 16;
	p->ccrb = r >> 24;
	p->hdr = hdr;
	if(hdr == Hdrdev)
		pcibars(p, 6);
	else if(hdr == Hdrbridge)
		pcibars(p, 2);
	for(l = &pcilist; *l != nil && (*l)->bdf < bdf; l = &(*l)->next)
		;
	p->next = *l;
	*l = p;
	npci++;
	return p;
}

/* where p's capability id is in its configuration space (PCI 3.0, 6.7), or -1 */
int
pcicap(Pcidev *p, int id)
{
	int off, n;

	if((pcicfgr(p->bdf, Pcistatus, 2) & Statcaps) == 0 || p->hdr > Hdrbridge)
		return -1;
	off = pcicfgr(p->bdf, Pcicapptr, 1);
	for(n = 0; n < 48 && off >= 0x40; n++){	/* 48 fit in the 192 bytes after the header: more is a loop */
		off &= ~3;
		if(pcicfgr(p->bdf, off, 1) == (u32)id)
			return off;
		off = pcicfgr(p->bdf, off+1, 1);
	}
	return -1;
}

/*
 * Whether only device 0 can be behind bridge p: it's a PCI Express root
 * port or a switch's downstream port, whose link has one device on it.
 * Some don't filter configuration cycles by device number, so the one
 * device answers at all 32 (Linux's only_one_child).
 */
static int
onelink(Pcidev *p)
{
	int off, type;

	if((off = pcicap(p, Cappcie)) < 0)
		return 0;
	type = pcicfgr(p->bdf, off+2, 2) >> 4 & 0xf;
	return type == Pcieroot || type == Pciedown;
}

/* every function on bus, and on the buses behind its bridges; -1 if memory ran out */
static int
pciscan(int bus, int depth, int ndev, u8 *seen)
{
	Pcidev *p;
	u32 bdf;
	int dev, fn, nfn, hdr, sec;

	if(seen[bus/8] & 1<<bus%8)
		return 0;
	seen[bus/8] |= 1<<bus%8;
	for(dev = 0; dev < ndev; dev++){
		nfn = 1;
		for(fn = 0; fn < nfn; fn++){
			bdf = bus<<8 | dev<<3 | fn;
			if(pcicfgr(bdf, Pcivid, 2) == 0xffff)
				continue;
			hdr = pcicfgr(bdf, Pcihdr, 1);
			if(fn == 0 && (hdr & 0x80))
				nfn = 8;
			if((p = pcinew(bdf, hdr & 0x7f)) == nil)
				return -1;
			if(p->hdr == Hdrbridge && depth < Maxdepth){
				sec = pcicfgr(bdf, Pcisecbus, 1);
				if(sec > bus && pciscan(sec, depth+1, onelink(p) ? 1 : 32, seen) < 0)
					return -1;
			}
		}
	}
	return 0;
}

void
pciinit(void)
{
	static u8 seen[256/8];
	char line[Linemax];
	Pcidev *p;
	int how;

	how = pciarchinit();
	if(how < 0){
		print("torch: pci: no configuration space\n");
		return;
	}
	pciecam = how;
	if(pciscan(0, 0, 32, seen) < 0)
		print("torch: pci: no memory for more than %d functions\n", npci);
	print("torch: pci %d functions, %s\n", npci, pciecam ? "ecam" : "ports");
	if(bootflag("debug", "pci"))
		for(p = pcilist; p != nil; p = p->next){
			pciline(line, sizeof line, p);
			print("torch: pci %s\n", line);
		}
}

/* n bytes as #P/pci shows a size: in K, M or G when it's a whole number of them */
static char*
sizestr(char *buf, int n, u64 size)
{
	if(size >= GB && size % GB == 0)
		snprint(buf, n, "%lluG", size / GB);
	else if(size >= MB && size % MB == 0)
		snprint(buf, n, "%lluM", size / MB);
	else if(size >= KB && size % KB == 0)
		snprint(buf, n, "%lluK", size / KB);
	else
		snprint(buf, n, "%llu", size);
	return buf;
}

/*
 * p as a line of #P/pci, without its newline: bus.device.function,
 * class.subclass.interface, vendor/device, each window as barN [io]
 * address size, and the driver that has it. Its length.
 */
static int
pciline(char *buf, int n, Pcidev *p)
{
	char size[24];
	int i, k;

	k = snprint(buf, n, "%d.%d.%d %02x.%02x.%02x %04x/%04x",
		p->bdf >> 8, (p->bdf >> 3) & 31, p->bdf & 7, p->ccrb, p->ccru, p->ccrp, p->vid, p->did);
	for(i = 0; i < 6; i++)
		if(p->mem[i].size != 0 && k < n)
			k += snprint(buf + k, n - k, "  bar%d %s%llx %s", i, p->mem[i].io ? "io " : "",
				p->mem[i].bar, sizestr(size, sizeof size, p->mem[i].size));
	if(p->driver != nil && k < n)
		k += snprint(buf + k, n - k, "  %s", p->driver);
	return k < n ? k : n - 1;
}

/* #P/pci: a line per function, in address order */
long
pciread(char *buf, long n, vlong off)
{
	Pcidev *p;
	char *s, *e;
	long r;

	s = malloc(npci * Linemax + 1);
	if(s == nil)
		error(Enomem);
	e = s;
	for(p = pcilist; p != nil; p = p->next){
		e += pciline(e, Linemax, p);
		*e++ = '\n';
	}
	*e = 0;
	if(waserror()){
		free(s);
		nexterror();
	}
	r = readstr(off, buf, n, s);
	poperror();
	free(s);
	return r;
}
