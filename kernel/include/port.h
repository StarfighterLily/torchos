/*
 * port.h: the portable kernel's data and functions.
 * Nothing here knows which architecture it's built for; what each
 * architecture must provide is in archfns.h.
 */

typedef struct Bootinfo	Bootinfo;
typedef struct Cpuinfo	Cpuinfo;
typedef struct Fbinfo	Fbinfo;
typedef struct Font	Font;
typedef struct Memrange	Memrange;
typedef struct Module	Module;
typedef struct Ureg	Ureg;		/* the registers saved by a trap: each architecture's dat.h */

/*
 * The address space, the same on both architectures (docs/kernel.md,
 * "The address spaces"): user below, kernel from KZERO up.
 */
#define KZERO	0xffff800000000000UL

extern char text[], etext[], erodata[], edata[], end[];	/* the kernel image's parts (kernel.ld) */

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
	uintptr	hhdm;		/* the direct map's offset, or 0 if the kernel must make one */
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

/* test.c */
void	kerneltest(char *name);

/* cons.c */
enum {
	Kmesgsize = 64*1024,
};
void	consadd(void (*puts)(char*, int));
void	consputs(char*, int);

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
