/*
 * port.h: the portable kernel's data and functions.
 * Nothing here knows which architecture it's built for; what each
 * architecture must provide is in archfns.h.
 */

typedef struct Bootinfo	Bootinfo;
typedef struct Cpuinfo	Cpuinfo;
typedef struct Fbinfo	Fbinfo;
typedef struct Font	Font;
typedef struct Lock	Lock;
typedef struct Memrange	Memrange;
typedef struct Module	Module;
typedef struct Page	Page;
typedef struct Ureg	Ureg;		/* the registers saved by a trap: each architecture's dat.h */

/*
 * The address space, the same on both architectures (docs/kernel.md,
 * "The address spaces"): user below, kernel from KZERO up.
 */
#define KZERO	0xffff800000000000UL	/* the direct map: physical address 0 */
#define VMAP	0xffffc00000000000UL	/* the vmap region: kernel stacks, device memory */
#define VMAPSIZE	(64*GB)

#define PGSHIFT	12
#define PGSIZE	(1UL<<PGSHIFT)
#define PGROUND(x)	(((uintptr)(x) + PGSIZE-1) & ~(PGSIZE-1))
#define PGTRUNC(x)	((uintptr)(x) & ~(PGSIZE-1))

#define KADDR(pa)	((void*)((uintptr)(pa) + KZERO))	/* physical to a pointer in the direct map */
#define PADDR(va)	((uintptr)(va) - KZERO)			/* and back */

extern char text[], etext[], erodata[], edata[], end[], esyms[];	/* the kernel image's parts (kernel.ld) */

/*
 * Bootinfo: what a boot path (Limine, or the Linux arm64 protocol) hands
 * to main(). docs/platforms.md, "Boot".
 */
enum {
	Musable,	/* free for the kernel to use */
	Mreserved,	/* never touch */
	Macpireclaim,	/* ACPI tables: usable once they've been read */
	Macpinvs,	/* ACPI's own storage: never touch */
	Mbad,		/* reported faulty */
	Mloader,	/* the boot loader's: usable once Bootinfo has been copied */
	Mkernel,	/* the kernel image and the modules */
	Mfb,		/* the framebuffer */
	Nmemtype,
};

struct Memrange {
	u64	base;		/* physical */
	u64	len;
	int	type;		/* Musable... */
};

struct Fbinfo {
	void	*va;		/* nil if there is no framebuffer */
	u64	pa;
	int	width;		/* pixels */
	int	height;
	int	stride;		/* bytes from one row to the next */
	int	bpp;		/* bits per pixel: 32, 24 or 16 */
	u8	rsize, rshift;	/* each colour's width and position in a pixel */
	u8	gsize, gshift;
	u8	bsize, bshift;
};

struct Module {
	char	*name;		/* its path on the boot medium */
	char	*args;
	void	*va;
	u64	len;
};

struct Cpuinfo {
	u32	id;		/* x86: the local APIC id. ARM: MPIDR */
	void	*how;		/* the boot path's way to start it */
};

struct Bootinfo {
	char	*loader;	/* "limine bios", "limine uefi", "linux" */
	Memrange *mem;	int nmem;
	uintptr	hhdm;		/* the direct map's offset: must be KZERO (the allocator runs on it before mmuinit) */
	u64	kpa;		/* where the kernel image is in physical memory: the address of text[] */
	Fbinfo	fb;
	u64	rsdp;		/* ACPI's root pointer (physical), or 0 */
	u64	dtb;		/* the device tree (physical), or 0 */
	Module	*mods;	int nmods;
	char	*cmdline;
	vlong	boottime;	/* seconds since 1970, or 0 if the loader doesn't know */
	Cpuinfo	*cpus;	int ncpus;
};

extern Bootinfo *bootinfo;

/* main.c */
void	main(Bootinfo*);
char*	bootarg(char *name, char *buf, int n);
int	bootflag(char *name, char *value);

/* panic.c */
noreturn void	panic(const char*, ...) __attribute__((format(printf, 1, 2)));
noreturn void	panicureg(Ureg*, const char*, ...) __attribute__((format(printf, 2, 3)));
void	backtrace(uintptr pc, uintptr fp);
const char*	symlookup(uintptr pc, uintptr *off);

/*
 * page.c: physical memory. Every frame the memory map calls RAM has a Page,
 * found by frame number in pages[].
 */
enum {
	/* who has a page */
	Onone,		/* not memory, or not ours to use */
	Ofree,
	Okernel,	/* page tables, stacks, the heap */
	Ouser,
	Oimage,		/* the image cache */
	Oblock,		/* the block cache */

	Maxorder = 10,	/* the largest block is 4 KB << 10: 4 MB */
	Nohead	= 0xff,	/* Page.order of a page that isn't the first of its block */
};

struct Page {
	Page	*next, *prev;	/* a free list, or a list of its owner's */
	void	*free;		/* alloc.c: the free objects in a slab */
	u32	ref;		/* references; alloc.c: objects in use in a slab */
	u8	owner;		/* Ofree... */
	u8	order;		/* of the block this page starts, free or not; else Nohead */
	u8	class;		/* alloc.c: which size, for a page of the heap */
};

extern Page *pages;
extern usize npage;		/* frames below the top of memory, holes included */

void	pageinit(void);
Page*	pagealloc(int order, int owner);	/* 4 KB << order, contents undefined; nil if there is none */
void	pagefree(Page*);
usize	pagesfree(void);
usize	pagestotal(void);
usize	pagesfreeorder(int order);		/* free blocks of exactly that order */
#define pagepa(p)	((uintptr)((p) - pages) << PGSHIFT)
#define pageva(p)	KADDR(pagepa(p))
#define papage(pa)	(&pages[(uintptr)(pa) >> PGSHIFT])

/* alloc.c: the kernel heap */
void*	malloc(usize);		/* zeroed; nil if there is no memory */
void	free(void*);		/* free(nil) does nothing */

/*
 * vmap.c: the vmap region, for what must be contiguous in virtual memory only.
 * Protections for kmap (archfns.h): everything mapped can be read.
 */
enum {
	Mapwrite	= 1<<0,
	Mapexec		= 1<<1,
	Mapuncached	= 1<<2,		/* device memory */

	Kstack	= 16*KB,		/* a kernel stack, with an unmapped page below it */
};
void*	vmap(uintptr pa, usize size);	/* map device memory, uncached; nil if it can't be done */
void	vunmap(void*, usize size);
void*	stackalloc(void);		/* a kernel stack; returns its top, or nil */
void	stackfree(void *top);

/* ubsan.c has no functions to call: the compiler calls its handlers */

/*
 * lock.c. A Lock is a spin lock for data an interrupt handler touches too:
 * ilock turns interrupts off until iunlock. Never held across a wait.
 */
struct Lock {
	u32	key;
	int	spl;		/* what splx gets back at iunlock */
};
void	ilock(Lock*);
void	iunlock(Lock*);
void	waitfor(int (*cond)(void*), void *arg);	/* idle until an interrupt handler makes cond true; sleep(), from N3 */

/*
 * timer.c: time. The architecture's clock interrupt calls tick() HZ times a
 * second; nsec() is nanoseconds since 1970.
 */
enum {
	HZ	= 100,
};
extern u64 ticks;		/* since boot */
extern u64 nintr;		/* interrupts taken, for sysstat (per CPU from N6) */
void	timeinit(void);
void	tick(Ureg*);
vlong	nsec(void);

/* test.c */
void	kerneltest(char *name);

/* cons.c */
enum {
	Kmesgsize = 64*1024,
	Kmesgspace = Kmesgsize + PGSIZE,	/* what page.c keeps for it: the ring and its header */
};
extern uintptr kmesgpa;			/* page.c: where kmesg lives in physical memory; 0 if nowhere */
void	lastloginit(void);
char*	lastlog(usize *n);		/* the boot before this one's kmesg, or nil */
void	consadd(void (*puts)(char*, int));
void	consputs(char*, int);		/* the kernel's own words: to kmesg and the console */
void	conswrite(char*, int);		/* a program's (so far the monitor's): to the console only */
int	conscol(void);			/* the column the next character goes in, counting from 0 */
long	kmesgread(char *buf, long n, u64 off);
extern void (*consscrollfn)(int);	/* set by a console that keeps scrollback */
void	consscroll(int dir);		/* back (-1) or forward (1) half a screen; 0: to the newest */

/*
 * tty.c: the line discipline (docs/graphics.md). Keys arrive at interrupt
 * level through ttyinput (runes) or ttyserial (a serial line's bytes) and
 * are edited and echoed by whoever reads.
 */
enum {
	/* keys that aren't characters, as runes in Unicode's private use area */
	KF	= 0xf000,		/* KF|1 to KF|12 are F1 to F12 */
	Khome	= KF|0x20,
	Kend,
	Kup,
	Kdown,
	Kleft,
	Kright,
	Kpgup,
	Kpgdown,
	Kins,
	Kdel	= 0x7f,
	Kesc	= 0x1b,
};
void	ttyinput(Rune);
void	ttyserial(uchar);
long	ttyread(char *buf, long n);	/* a line, or part of one; 0 at end of input; -1 if interrupted */
char*	ttyctl(char *cmd);		/* consctl: rawon, rawoff, echo on|off, history on|off; nil, or what's wrong */
int	ttyctlread(char *buf, int n);

/*
 * kbd.c: the keyboard layer. A driver reports each key going down or up;
 * a key's number is its PC scan code (set 1), with 0x80 added for the keys
 * that send an 0xE0 prefix.
 */
void	kbdkey(int key, int down);
void	kbdopen(void);			/* #c/kbd: take the keyboard from the console */
void	kbdclose(void);
int	kbdread(char *buf, int n);	/* the next event as a line: "d a A", "u a" */

/* mouse.c: the pointer, which #m will serve (N8) */
void	mousetrack(int dx, int dy, int buttons);
int	mouseread(char *buf, int n);	/* "m x y buttons", waiting for a change */

/* monitor.c: the kernel's own command line, until there are processes */
noreturn void	monitor(void);

/* a bitmap font: one cell size, glyphs sorted by rune (build/ARCH/gen/font.c) */
struct Font {
	int	width, height;
	int	nglyph;
	const Rune	*runes;
	const uchar	*bits;	/* per glyph, height rows of (width+7)/8 bytes */
};
extern Font font8x16, font16x32;

/* drivers */
void	uartinit(void);			/* drivers/uart16550.c */
void	fbconsinit(Fbinfo*);		/* drivers/fb.c */
void	fbconsinit2(void);		/* once there's a heap: scrollback */
void	fbsize(int *w, int *h);		/* the screen in pixels; 0 by 0 if there is none */
