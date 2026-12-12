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
 * 6.1 and 6.2 (the type 0 and type 1 headers), 6.2.5.1 (BARs) and 6.8
 * (MSI and MSI-X).
 *
 * Once they're found, each function is offered to the drivers the
 * architecture lists (pcidrivers) until one takes it.
 */

enum {
	Pcivid	= 0x00,
	Pcicmd	= 0x04,
	Pcistatus = 0x06,
	Pcirid	= 0x08,		/* revision, then programming interface, subclass, class */
	Pcihdr	= 0x0e,		/* header type; bit 7: the device has more than one function */
	Pcibar0	= 0x10,
	Pciintpin = 0x3d,	/* 1 to 4, INTA# to INTD#; 0 none */
	Pcisecbus = 0x19,	/* a bridge's: the bus behind it */
	Pcicapptr = 0x34,	/* the first capability */

	Cmdio	= 1<<0,		/* decode the I/O BARs */
	Cmdmem	= 1<<1,		/* decode the memory BARs */
	Cmdbme	= 1<<2,		/* the function may write to memory, which is what an MSI is */
	Cmdintxoff = 1<<10,	/* don't raise the INTx line */
	Statcaps = 1<<4,	/* the function has a capability list */

	Capmsi	= 0x05,		/* 6.8.1 */
	Msienable = 1<<0,
	Msimme	= 7<<4,		/* how many vectors are enabled, as a power of two */
	Msi64	= 1<<7,		/* the address has a top half */
	Msimask	= 1<<8,		/* a mask register follows the data */

	Capmsix	= 0x11,		/* 6.8.2 */
	Msixmaskall = 1<<14,
	Msixenable = 1<<15,
	Msixentry = 16,		/* a table entry: the address, its top half, the data, vector control */
	Msixmasked = 1<<0,	/* in vector control */

	/* PCI Express Base Specification 4.0, 7.5.3: the PCI Express capability, and its port types */
	Cappcie	= 0x10,
	Pcieroot = 4,
	Pciedown = 6,

	Barios	= 1<<0,		/* in a BAR: an I/O window */
	Bar64	= 2<<1,		/* a memory window whose address goes on in the next BAR */

	Hdrdev	= 0,
	Hdrbridge = 1,

	Maxdepth = 16,		/* bridges behind bridges: more is a loop in a broken machine's numbering */
	Linemax	= 40 + 10 + 6*40 + KNAMELEN,	/* a line of #P/pci, with its newline */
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

typedef struct Window Window;
struct Window {
	u64	base, end;
	u64	next;		/* where the next BAR may go */
};

/* a place for size bytes in w, naturally aligned (as a BAR must be), and below lim; 0 if there's none */
static u64
winalloc(Window *w, u64 size, u64 lim)
{
	u64 a;

	if(w->end == 0)
		return 0;
	a = (w->next + size - 1) & ~(size - 1);
	if(a < w->next || a + size < a || a + size > w->end || a + size > lim)
		return 0;
	w->next = a + size;
	return a;
}

/*
 * Memory BARs no firmware has placed (AArch64's Linux entry: nothing ran
 * before the kernel), each put in a window the architecture says the host
 * bridge decodes, above any BAR already in it: a 64-bit BAR above 4 GB if
 * there's room there, else below. Functions on the first bus only: no
 * bridge's windows are set up, and with no firmware nothing behind one has
 * been numbered. I/O BARs aren't placed.
 */
static void
pciplace(void)
{
	Window w[2];
	Pcidev *p;
	u64 a, bar, end;
	u32 lo, cmd;
	int i, k, n;

	n = 0;
	for(k = 0; k < 2; k++){
		w[k].end = 0;
		if(pciwindow(k, &w[k].base, &a) == 0 && a != 0){
			w[k].end = w[k].base + a;
			n++;
		}
		w[k].next = w[k].base;
	}
	if(n == 0)
		return;
	for(p = pcilist; p != nil; p = p->next)
		for(i = 0; i < 6; i++){
			bar = p->mem[i].bar;
			end = bar + p->mem[i].size;
			for(k = 0; k < 2; k++)
				if(p->mem[i].size != 0 && !p->mem[i].io && bar != 0 && bar >= w[k].base && bar < w[k].end &&
				   end > w[k].next)
					w[k].next = end;
		}
	n = 0;
	for(p = pcilist; p != nil; p = p->next){
		if(p->bdf >> 8 != 0 || p->hdr != 0)
			continue;
		cmd = pcicfgr(p->bdf, Pcicmd, 2);
		pcicfgw(p->bdf, Pcicmd, 2, cmd & ~(Cmdio|Cmdmem));
		for(i = 0; i < 6; i++){
			if(p->mem[i].size == 0 || p->mem[i].io || p->mem[i].bar != 0)
				continue;
			lo = pcicfgr(p->bdf, Pcibar0 + 4*i, 4);
			a = 0;
			if((lo & 6) == Bar64)
				a = winalloc(&w[1], p->mem[i].size, ~0ULL);
			if(a == 0)
				a = winalloc(&w[0], p->mem[i].size, (lo & 6) == Bar64 ? ~0ULL : 4ULL*GB);
			if(a == 0){
				print("torch: pci %d.%d.%d: no room for bar%d, %llu bytes\n",
					p->bdf >> 8, p->bdf >> 3 & 0x1f, p->bdf & 7, i, p->mem[i].size);
				continue;
			}
			pcicfgw(p->bdf, Pcibar0 + 4*i, 4, (u32)a | (lo & 0xf));
			if((lo & 6) == Bar64)
				pcicfgw(p->bdf, Pcibar0 + 4*(i+1), 4, a >> 32);
			p->mem[i].bar = a;
			n++;
		}
		pcicfgw(p->bdf, Pcicmd, 2, cmd);
	}
	if(n > 0)
		print("torch: pci: %d windows placed\n", n);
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

void
pcienable(Pcidev *p)
{
	/* INTx is off unless pcilineenable puts it on */
	pcicfgw(p->bdf, Pcicmd, 2, pcicfgr(p->bdf, Pcicmd, 2) | Cmdmem | Cmdio | Cmdintxoff);
}

/*
 * Let p read and write memory (DMA, and MSI's writes), or stop it: a
 * function that isn't a bus master can't start a memory transaction
 * (PCI 3.0, 6.2.2), so a device the driver gave up on can't write into
 * buffers that are freed.
 */
void
pcimaster(Pcidev *p, int on)
{
	u32 cmd;

	cmd = pcicfgr(p->bdf, Pcicmd, 2);
	pcicfgw(p->bdf, Pcicmd, 2, on ? cmd | Cmdbme : cmd & ~Cmdbme);
}

/* the MSI-X table whose capability is at off, mapped, and its entries in *n; nil if the BAR it's in isn't placed */
static volatile u32*
msixtable(Pcidev *p, int off, int *n)
{
	u32 t;
	int bir;

	*n = (pcicfgr(p->bdf, off+2, 2) & 0x7ff) + 1;
	t = pcicfgr(p->bdf, off+4, 4);
	bir = t & 7;
	t &= ~7u;
	if(bir > 5 || p->mem[bir].size == 0 || p->mem[bir].io || p->mem[bir].bar == 0 ||
	   (u64)t + *n*Msixentry > p->mem[bir].size)
		return nil;
	return vmap(p->mem[bir].bar + t, *n*Msixentry);
}

/*
 * Call f(ureg, arg) on each interrupt from p, which comes by MSI-X if p
 * has it and its table can be reached, otherwise by MSI: one vector, the
 * table's first entry or MSI's one message. Its INTx line is turned off,
 * and bus mastering on, since an MSI is a write to memory by the device.
 * -1, with p as it was, if it has neither, there are no vectors left, or
 * the message's address needs more bits than its MSI has (on a machine
 * where it can: the vector is then lost, but never raised).
 */
int
pciintrenable(Pcidev *p, void (*f)(Ureg*, void*), void *arg, char *name)
{
	volatile u32 *e;
	u64 addr;
	u32 cmd, ctl, data;
	int msix, msi, d, i, n;

	if(p->intr != nil)
		return -1;
	cmd = pcicfgr(p->bdf, Pcicmd, 2);
	msix = pcicap(p, Capmsix);
	msi = pcicap(p, Capmsi);
	e = nil;
	n = 0;
	if(msix >= 0){
		pcicfgw(p->bdf, Pcicmd, 2, cmd | Cmdmem);	/* the table is in a BAR */
		if((e = msixtable(p, msix, &n)) == nil)
			pcicfgw(p->bdf, Pcicmd, 2, cmd);
	}
	if(e == nil && msi < 0)
		return -1;
	if(intrmsi(p, f, arg, name, &addr, &data) < 0 ||
	   (e == nil && (addr >> 32) != 0 && (pcicfgr(p->bdf, msi+2, 2) & Msi64) == 0)){
		if(e != nil){
			vunmap((void*)e, n*Msixentry);
			pcicfgw(p->bdf, Pcicmd, 2, cmd);
		}
		return -1;
	}
	if(msi >= 0){
		/* MSI and MSI-X must not both be on: this one is off from here, or made the source */
		ctl = pcicfgr(p->bdf, msi+2, 2);
		pcicfgw(p->bdf, msi+2, 2, ctl & ~(Msienable|Msimme));
	}
	if(e != nil){
		/*
		 * The whole function is masked while the table is written
		 * (6.8.2.9); every entry but the first is masked, in case
		 * firmware used them, and the first given the message.
		 */
		ctl = pcicfgr(p->bdf, msix+2, 2);
		pcicfgw(p->bdf, msix+2, 2, ctl | Msixenable | Msixmaskall);
		for(i = 1; i < n; i++)
			e[4*i+3] |= Msixmasked;
		e[0] = addr;
		e[1] = addr >> 32;
		e[2] = data;
		e[3] &= ~Msixmasked;
		pcicfgw(p->bdf, msix+2, 2, (ctl | Msixenable) & ~Msixmaskall);
		vunmap((void*)e, n*Msixentry);
		p->intr = "msix";
	}else{
		ctl = pcicfgr(p->bdf, msi+2, 2);
		pcicfgw(p->bdf, msi+4, 4, addr);
		d = msi+8;
		if(ctl & Msi64){
			pcicfgw(p->bdf, msi+8, 4, addr >> 32);
			d = msi+12;
		}
		pcicfgw(p->bdf, d, 2, data);
		if(ctl & Msimask)
			pcicfgw(p->bdf, d+4, 4, pcicfgr(p->bdf, d+4, 4) & ~1u);
		pcicfgw(p->bdf, msi+2, 2, (ctl & ~Msimme) | Msienable);
		p->intr = "msi";
	}
	pcicfgw(p->bdf, Pcicmd, 2, pcicfgr(p->bdf, Pcicmd, 2) | Cmdbme | Cmdintxoff);
	return 0;
}

/*
 * The same by the function's INTx pin, for one with no MSI: the line it's
 * wired to is the architecture's to find (docs/kernel.md, "Interrupts").
 * Others may be wired to the same: a driver's function has its INTx off
 * unless it's here, and one that has no driver, and may have been left with
 * something to say, has it turned off.
 */
int
pcilineenable(Pcidev *p, void (*f)(Ureg*, void*), void *arg, char *name)
{
	Pcidev *q;
	int pin;

	if(p->intr != nil || (pin = pcicfgr(p->bdf, Pciintpin, 1)) < 1 || pin > 4)
		return -1;
	for(q = pcilist; q != nil; q = q->next)
		if(q->intr == nil && q->hdr == Hdrdev)
			pcicfgw(q->bdf, Pcicmd, 2, pcicfgr(q->bdf, Pcicmd, 2) | Cmdintxoff);
	if(archpciline(p, pin - 1, f, arg, name) < 0)
		return -1;
	p->intr = "intx";
	pcicfgw(p->bdf, Pcicmd, 2, pcicfgr(p->bdf, Pcicmd, 2) & ~Cmdintxoff);
	return 0;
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
	Pcidrv *d;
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
	pciplace();
	for(p = pcilist; p != nil; p = p->next)
		for(d = pcidrivers; d->probe != nil && p->driver == nil; d++)
			d->probe(p);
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
 * class.subclass.interface, vendor/device, irq and how if it's enabled,
 * each window as barN [io] address size, and the driver that has it.
 * Its length.
 */
static int
pciline(char *buf, int n, Pcidev *p)
{
	char size[24];
	int i, k;

	k = snprint(buf, n, "%d.%d.%d %02x.%02x.%02x %04x/%04x",
		p->bdf >> 8, (p->bdf >> 3) & 31, p->bdf & 7, p->ccrb, p->ccru, p->ccrp, p->vid, p->did);
	if(p->intr != nil && k < n)
		k += snprint(buf + k, n - k, "  irq %s", p->intr);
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
