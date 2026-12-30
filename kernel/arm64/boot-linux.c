#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "fns.h"

/*
 * The Linux arm64 boot path (docs/platforms.md, "The Linux arm64 boot
 * protocol"), after head.S: at EL1 on the boot tables, with the image at
 * its link address and the device tree in the direct map. This file makes
 * a Bootinfo of the device tree, and the direct map of memory that the
 * page allocator wants before mmuinit:
 *
 *	memory		/memory nodes' reg, less what /reserved-memory keeps
 *			(a no-map region is left out altogether: it may be
 *			secure, and even a speculative look at it can fault),
 *			the memory reservation block's entries, the kernel,
 *			the device tree and the ramdisk
 *	the ramdisk	/chosen's linux,initrd-start and -end: root.tar
 *	command line	/chosen's bootargs
 *	framebuffer	a simple-framebuffer node, if the loader left one
 *	CPUs		/cpus' cpu nodes whose enable-method is PSCI's
 *
 * Other CPUs are started by PSCI's CPU_ON at linuxapentry (head.S).
 */

enum {
	Maxmem	= 128,
	Maxcpu	= 64,
	Ndmtables = 32,		/* pages for the direct map's tables, at most */

	Block	= 0x0000000000000701,	/* head.S's: a block or page of normal memory, valid, AF, inner shareable */
	Attrnc	= 2<<2,			/* MAIR's normal non-cacheable, not write-back */
};

enum {
	Psci64cpuon = 0xc4000003,	/* PSCI's CPU_ON, 64-bit arguments */
};

#define PTEnx	(3ULL<<53)	/* PXN, UXN */
#define PTEaddr	0x0000fffffffff000ULL
#define LVLSIZE(l)	(PGSIZE << (9*(l)))

extern char imagesize[];	/* kernel.ld: an absolute symbol, the image's size with BSS */
extern u64 bootl0hi[512];	/* head.S */
void	linuxapentry(void);

static Bootinfo bi;
static Memrange mem[Maxmem];
static Module mods[1];
static Cpuinfo cpus[Maxcpu];
/* a page more than they need, for the first page boundary: cproc's QBE aligns data to 64 bytes at most (D18) */
static uchar dmspace[(Ndmtables+1)*PGSIZE];
static int ndmtables;
char *bootproblem;		/* what went wrong before there was a console: archinit says */

/* where a variable of the image is in physical memory */
static u64
imagepa(void *va)
{
	return bi.kpa + ((uintptr)va - (uintptr)text);
}

/*
 * Memory as a list of ranges, each of one type, in order and not
 * overlapping: carve marks [base, base+len) as type within what's there.
 */
static void
addmem(u64 base, u64 len, int type)
{
	if(bi.nmem == Maxmem && len > 0)
		bootproblem = "more ranges of memory than Maxmem: some left out";
	if(bi.nmem < Maxmem && len > 0){
		mem[bi.nmem].base = base;
		mem[bi.nmem].len = len;
		mem[bi.nmem].type = type;
		bi.nmem++;
	}
}

static void
carve(u64 base, u64 len, int type)
{
	u64 end, rend;
	Memrange r;
	int n;

	end = base + len;
	n = bi.nmem;
	for(int i = 0; i < n; i++){
		r = mem[i];
		rend = r.base + r.len;
		if(r.type != Musable || end <= r.base || base >= rend)
			continue;
		/* r becomes up to three: before, the carved part, after */
		mem[i].len = 0;
		if(r.base < base)
			addmem(r.base, base - r.base, Musable);
		addmem(base > r.base ? base : r.base, (end < rend ? end : rend) - (base > r.base ? base : r.base), type);
		if(end < rend)
			addmem(end, rend - end, Musable);
	}
}

/* take a range out altogether: no-map memory */
static void
cut(u64 base, u64 len)
{
	carve(base, len, Mbad);
	for(int i = 0; i < bi.nmem; i++)
		if(mem[i].type == Mbad && mem[i].base >= base && mem[i].base + mem[i].len <= base + len)
			mem[i].len = 0;
}

static void
sortmem(void)
{
	Memrange t;
	int n;

	n = 0;
	for(int i = 0; i < bi.nmem; i++)
		if(mem[i].len > 0)
			mem[n++] = mem[i];
	bi.nmem = n;
	for(int i = 1; i < n; i++)
		for(int j = i; j > 0 && mem[j-1].base > mem[j].base; j--){
			t = mem[j];
			mem[j] = mem[j-1];
			mem[j-1] = t;
		}
}

static void
memory(u64 initrd, u64 initrdlen)
{
	int node, len, ac, sc, n;
	u64 base, size;
	u32 *p;
	char *t;

	/* /memory nodes go by device_type, not compatible */
	for(node = dtnext(dtpath("/")); node >= 0; node = dtnext(node)){
		t = dtstr(node, "device_type");
		if(t == nil || strcmp(t, "memory") != 0)
			continue;
		for(int i = 0; dtreg(node, i, &base, &size) == 0; i++)
			addmem(base, size, Musable);
	}
	/* the memory reservation block: (address, size) pairs, big-endian, to a pair of zeros, within the blob */
	p = (u32*)((uchar*)KADDR(bi.dtb) + be32((uchar*)KADDR(bi.dtb) + 16));
	for(; (uchar*)(p + 4) <= (uchar*)KADDR(bi.dtb) + dtbsize(); p += 4){
		base = dtcells(p, 2);
		size = dtcells(p + 2, 2);
		if(base == 0 && size == 0)
			break;
		carve(base, size, Mreserved);
	}
	/* /reserved-memory's children */
	node = dtpath("/reserved-memory");
	if(node >= 0){
		ac = dtpropu32(node, "#address-cells", 2);
		sc = dtpropu32(node, "#size-cells", 2);
		for(int c = dtnext(node); c >= 0; c = dtnext(c)){
			p = dtprop(c, "reg", &len);
			if(dtparent(c) != node || p == nil || ac > 2 || sc > 2 || ac + sc == 0)
				continue;
			n = len / (4*(ac+sc));
			for(int i = 0; i < n; i++, p += ac+sc){
				if(dtprop(c, "no-map", nil) != nil)
					cut(dtcells(p, ac), dtcells(p + ac, sc));
				else
					carve(dtcells(p, ac), dtcells(p + ac, sc), Mreserved);
			}
		}
	}
	if(bi.fb.pa != 0)
		carve(PGTRUNC(bi.fb.pa), PGROUND(bi.fb.pa + (u64)bi.fb.stride * bi.fb.height) - PGTRUNC(bi.fb.pa), Mfb);
	carve(bi.kpa, PGROUND((uintptr)imagesize), Mkernel);
	carve(PGTRUNC(bi.dtb), PGROUND(bi.dtb + dtbsize()) - PGTRUNC(bi.dtb), Mloader);
	if(initrdlen > 0)
		carve(PGTRUNC(initrd), PGROUND(initrd + initrdlen) - PGTRUNC(initrd), Mkernel);
	sortmem();
	bi.mem = mem;
}

/*
 * The direct map of [pa, end) in the boot tables, normal memory, in the
 * largest blocks that fit, around what's there already (head.S's blocks
 * for the device tree). Tables come from dmtables, and like head.S's are in
 * the image, reached at its link address.
 */
static u64*
dmwalk(u64 va, int level)
{
	u64 *t, *e;

	t = bootl0hi;
	for(int l = 3;; l--){
		e = &t[(va >> (PGSHIFT + 9*l)) & 0x1ff];
		if(l == level)
			return e;
		if(!(*e & 1)){
			if(ndmtables == Ndmtables){
				bootproblem = "out of pages for the direct map's tables: some memory isn't mapped";
				return nil;
			}
			*e = imagepa((u64*)PGROUND(dmspace) + 512*ndmtables++) | 3;
		}else if(!(*e & 2))
			return nil;	/* a block: it's mapped already */
		t = (u64*)(text + ((*e & PTEaddr) - bi.kpa));	/* every table here is the image's, not yet in the direct map */
	}
}

static void
dmmap(u64 pa, u64 end, u64 attr)
{
	u64 *e;
	int l;

	while(pa < end){
		if((pa & (LVLSIZE(2)-1)) == 0 && end - pa >= LVLSIZE(2))
			l = 2;
		else if((pa & (LVLSIZE(1)-1)) == 0 && end - pa >= LVLSIZE(1))
			l = 1;
		else
			l = 0;
		e = dmwalk((uintptr)KADDR(pa), l);
		if(e == nil && l > 0){
			/* the level above is a table already: smaller blocks */
			e = dmwalk((uintptr)KADDR(pa), l-1);
			l--;
		}
		if(e != nil && !(*e & 1))
			*e = pa | Block | attr | PTEnx | (l == 0 ? 2 : 0);
		pa += LVLSIZE(l);
	}
}

static void
directmap(void)
{
	Memrange *r;

	for(r = mem; r < mem + bi.nmem; r++)
		if(r->type != Mfb)
			dmmap(PGTRUNC(r->base), PGROUND(r->base + r->len), 0);
	/* the screen, uncached (MAIR's third type), for the early console */
	if(bi.fb.pa != 0){
		dmmap(PGTRUNC(bi.fb.pa), PGROUND(bi.fb.pa + (u64)bi.fb.stride * bi.fb.height), Attrnc);
		bi.fb.va = KADDR(bi.fb.pa);
	}
	dsb(ishst);
	tlbiall();
	dsb(nsh);
	isb();
}

/*
 * A simple-framebuffer the loader left lit (the Devicetree binding
 * "display/simple-framebuffer"): in the direct map uncached (directmap),
 * and write-combining once mmuinit maps it.
 */
static void
framebuffer(void)
{
	static struct {
		char	*name;
		int	bpp;
		u8	rs, rsh, gs, gsh, bs, bsh;
	} fmt[] = {
		{"a8r8g8b8", 32, 8, 16, 8, 8, 8, 0},
		{"x8r8g8b8", 32, 8, 16, 8, 8, 8, 0},
		{"a8b8g8r8", 32, 8, 0, 8, 8, 8, 16},
		{"x8b8g8r8", 32, 8, 0, 8, 8, 8, 16},
		{"r5g6b5", 16, 5, 11, 6, 5, 5, 0},
	};
	u64 pa, size;
	char *f;
	int node;

	node = dtfind("simple-framebuffer", -1);
	if(node < 0 || dtreg(node, 0, &pa, &size) < 0 || (f = dtstr(node, "format")) == nil)
		return;
	for(int i = 0; i < (int)nelem(fmt); i++)
		if(strcmp(f, fmt[i].name) == 0){
			bi.fb.pa = pa;
			bi.fb.width = dtpropu32(node, "width", 0);
			bi.fb.height = dtpropu32(node, "height", 0);
			bi.fb.stride = dtpropu32(node, "stride", 0);
			bi.fb.bpp = fmt[i].bpp;
			bi.fb.rsize = fmt[i].rs;
			bi.fb.rshift = fmt[i].rsh;
			bi.fb.gsize = fmt[i].gs;
			bi.fb.gshift = fmt[i].gsh;
			bi.fb.bsize = fmt[i].bs;
			bi.fb.bshift = fmt[i].bsh;
		}
}

static void
processors(void)
{
	int node, ac;
	char *how;
	u64 me;

	me = mpidr();
	cpus[0].id = me;
	bi.ncpus = 1;
	node = dtpath("/cpus");
	if(node < 0){
		bi.cpus = cpus;
		return;
	}
	ac = dtpropu32(node, "#address-cells", 1);
	/* its children, not cpu-map's */
	for(int c = dtnext(node); c >= 0 && bi.ncpus < Maxcpu; c = dtnext(c)){
		u32 *reg;
		int len;
		char *t;
		u64 id;

		t = dtstr(c, "device_type");
		reg = dtprop(c, "reg", &len);
		if(dtparent(c) != node || t == nil || strcmp(t, "cpu") != 0 || reg == nil || len < ac*4)
			continue;
		id = dtcells(reg, ac) & Mpidraff;
		how = dtstr(c, "enable-method");
		if(id == me || how == nil || strcmp(how, "psci") != 0 || (dtstr(c, "status") != nil && strcmp(dtstr(c, "status"), "okay") != 0))
			continue;
		cpus[bi.ncpus].id = id;
		cpus[bi.ncpus].how = (void*)1;	/* anything but nil: it's started by PSCI */
		bi.ncpus++;
	}
	bi.cpus = cpus;
}

static struct {
	void	(*fn)(void*);
	void	*arg;
} apctx;

/* on its own stack in the image (head.S's apstack), on the boot tables */
void
linuxapstart(void)
{
	apctx.fn(apctx.arg);
	archhalt();
}

static void
linuxcpustart(Cpuinfo *c, void (*fn)(void*), void *arg)
{
	int r;

	if(fn == nil)
		return;
	apctx.fn = fn;
	apctx.arg = arg;
	dsb(ish);
	r = psci(Psci64cpuon, c->id, imagepa(linuxapentry), 0);
	if(r != 0)
		print("torch: cpu: psci cpu_on of %#llx: %d\n", c->id, r);
}

/* from head.S, on its stack: dtb and kpa physical addresses */
void
linuxstart(u64 dtb, u64 kpa)
{
	u64 initrd, initrdend;
	int chosen, len;
	u32 *p;

	bi.loader = "linux";
	bi.kpa = kpa;
	bi.dtb = dtb;
	bi.hhdm = KZERO;
	if(dtbinit(dtb) < 0)
		archhalt();		/* no tree, no console: nothing to say it with */
	chosen = dtpath("/chosen");
	initrd = initrdend = 0;
	if((p = dtprop(chosen, "linux,initrd-start", &len)) != nil)
		initrd = dtcells(p, len / 4);
	if((p = dtprop(chosen, "linux,initrd-end", &len)) != nil)
		initrdend = dtcells(p, len / 4);
	if(initrdend < initrd)
		initrdend = initrd;
	framebuffer();
	memory(initrd, initrdend - initrd);
	directmap();
	if(initrdend > initrd){
		mods[0].name = "initrd root.tar";
		mods[0].args = "";
		mods[0].va = KADDR(initrd);
		mods[0].len = initrdend - initrd;
		bi.mods = mods;
		bi.nmods = 1;
	}
	bi.cmdline = dtstr(chosen, "bootargs");
	if(bi.cmdline == nil)
		bi.cmdline = "";
	processors();
	bootcpustart = linuxcpustart;
	main(&bi);
	archhalt();
}
