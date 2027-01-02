/*
 * port.h: the portable kernel's data and functions.
 * Nothing here knows which architecture it's built for; what each
 * architecture must provide is in archfns.h.
 */

typedef struct Bootinfo	Bootinfo;
typedef struct Chan	Chan;
typedef struct Cpuinfo	Cpuinfo;
typedef struct Dev	Dev;
typedef struct Dir	Dir;
typedef struct Dirtab	Dirtab;
typedef struct Egrp	Egrp;
typedef struct Env	Env;
typedef struct Fgrp	Fgrp;
typedef struct Mhead	Mhead;
typedef struct Mount	Mount;
typedef struct Pgrp	Pgrp;
typedef struct Qid	Qid;
typedef struct Ref	Ref;
typedef struct Fbinfo	Fbinfo;
typedef struct Fbroom	Fbroom;
typedef struct Font	Font;
typedef struct Image	Image;
typedef struct Label	Label;
typedef struct Lock	Lock;
typedef struct Mach	Mach;
typedef struct Memrange	Memrange;
typedef struct Module	Module;
typedef struct Page	Page;
typedef struct Pcidev	Pcidev;
typedef struct Pte	Pte;
typedef struct Segment	Segment;
typedef struct Tos	Tos;
typedef struct Waitq	Waitq;
typedef struct Plimit	Plimit;
typedef struct Proc	Proc;
typedef struct QLock	QLock;
typedef struct Rendez	Rendez;
typedef struct Rgrp	Rgrp;
typedef struct Sema	Sema;
typedef struct Timer	Timer;
typedef struct Union	Union;
typedef struct Uread	Uread;
typedef struct Ureg	Ureg;		/* the registers saved by a trap: each architecture's dat.h */

/*
 * The address space, the same on both architectures (docs/kernel.md,
 * "The address spaces"): user below, kernel from KZERO up. The direct map
 * is where Limine puts it, which on AArch64 is the bottom of TTBR1's half.
 */
#ifdef __aarch64__
#define KZERO	0xffff000000000000UL	/* the direct map: physical address 0 */
#else
#define KZERO	0xffff800000000000UL
#endif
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
	u64	id;		/* x86: the local APIC id. ARM: MPIDR's affinity */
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
	Module	kfile;		/* the kernel's file as the loader found it (len 0 if it didn't say) */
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
int	symindex(uintptr pc);	/* which of the kernel's symbols holds pc, or -1 */
const char*	symbol(u32 i);
u32	nsymbols(void);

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
	Ocached,	/* free, in a CPU's cache of single pages */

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
Page*	pagealloclow(int order, int owner);	/* below 4 GB, for a device that reaches no further; nil */
void	pagefree(Page*);
void	putpage(Page*);		/* one reference fewer: freed with the last */
usize	pagesfree(void);
usize	pagestotal(void);
usize	pagesfreeorder(int order);		/* free blocks of exactly that order */
void	pagedrain(void);	/* every CPU's cached pages back to the free lists */
#define pagepa(p)	((uintptr)((p) - pages) << PGSHIFT)
#define pageva(p)	KADDR(pagepa(p))
#define papage(pa)	(&pages[(uintptr)(pa) >> PGSHIFT])

/*
 * Commit (docs/kernel.md, "Commit"), in pages: what user memory, kernel
 * stacks and pipes might need, never more than the limit.
 */
int	commit(usize n);	/* -1 if that would pass the limit, even with what the caches give back */
int	commitfree(usize n);	/* the same, but asking the caches for nothing */
void	uncommit(usize n);
usize	committed(usize *limit);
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
	Mapcombine	= 1<<3,		/* the screen's: writes may be gathered and sent together (write-combining), reads are slow */

	Kstack	= 16*KB,		/* a kernel stack, with an unmapped page below it */
};
void*	vmap(uintptr pa, usize size);	/* map device memory, uncached; nil if it can't be done */
void*	vmapcombine(uintptr pa, usize size);	/* a framebuffer: write-combining */
void	vunmap(void*, usize size);
void	vmapflush(void);	/* addresses given back that other CPUs may have cached: flushed, to be used again */
void*	stackalloc(void);		/* a kernel stack; returns its top, or nil */
void	stackfree(void *top);

/* ubsan.c has no functions to call: the compiler calls its handlers */

/*
 * lock.c. A Lock is a spin lock for data an interrupt handler touches too:
 * ilock turns interrupts off until iunlock. Never held across a wait, or
 * while user memory is touched (which may fault, and wait), or while
 * other CPUs are asked to flush their TLBs (which they can't while they
 * spin for it).
 *
 * The big lock (docs/kernel.md, "Locks") is held by whatever process is
 * running in the kernel, and let go while it sleeps (sched.c); interrupt
 * handlers don't take it.
 *
 * Lock order, outermost first: the big lock; QLocks (one waited for lets the
 * big lock go, so it may also be taken holding one); a rendezvous group's
 * lock, a segment's semalock, a mount's, a serial line's, a terminal's keys', famlock; proclock; a Rendez's lock
 * (postnote takes it after the process's rlock, but only if it's free); a
 * process's rlock; limitlock; a run queue's; a file table's, the vmap
 * region's; the heap's; the kernel's page tables'; a CPU's page cache; the
 * page allocator's; the console's. Those not here (a timer list's, the
 * commit's, the caches') hold nothing else while they're held, but that
 * commit's are taken holding limitlock's callers' none.
 *
 * Touching user memory may fault, and the fault wait for another process
 * sharing the memory, so it may let the big lock go: no pointer the big
 * lock keeps good (a Proc from pidproc, an Env) is kept across it.
 */
struct Lock {
	u32	key;
	int	spl;		/* what splx gets back at iunlock */
};
void	ilock(Lock*);
void	iunlock(Lock*);
int	canilock(Lock*);	/* take it if it's free: 1 if taken */
void	biglock(void);		/* up takes the big lock, which it doesn't hold */
void	bigunlock(void);
void	bigbreathe(void);	/* if others are waiting for it, let them have it a moment */
void	bigacquire(void);	/* this CPU takes it: the scheduler's, for the process it's about to run */
void	bigrelease(void);

/* a count of references, changed atomically (chan.c) */
struct Ref {
	long	ref;
};
long	incref(Ref*);
long	decref(Ref*);

/*
 * timer.c: time. The architecture's clock interrupt calls tick() HZ times a
 * second; nsec() is nanoseconds since 1970. A Timer calls f(arg) at
 * interrupt level once archns() has reached when.
 */
enum {
	HZ	= 100,
};
struct Timer {
	Timer	*next;
	u64	when;		/* archns() */
	void	(*f)(void*);
	void	*arg;
	int	queued;
	int	cpu;		/* whose list it is, or was last, on */
};
extern u64 ticks;		/* since boot */
void	timeinit(void);
void	tick(Ureg*);
vlong	nsec(void);
void	settime(vlong sec);	/* the time of day is now sec seconds since 1970 */
void	timeradd(Timer*);	/* (again, if it is already waiting: it moves) */
void	timerdel(Timer*);	/* and wait for f, if another CPU is calling it: hold no lock f takes */

/*
 * Processes (docs/kernel.md, "Processes", "Scheduling"). m is this CPU's
 * Mach and up the process it is running, nil in the scheduler.
 *
 * A Label is a place to come back to: setlabel returns 0 when called and 1
 * when gotolabel goes back to it, as setjmp and longjmp do. It holds what
 * the C calling convention says a call keeps, on any architecture this
 * kernel is built for (x86-64 needs 8 words, AArch64 13).
 */
struct Label {
	uintptr	sp;
	uintptr	pc;
	uintptr	r[12];
};

enum {
	/* Proc.state */
	Dead	= 0,
	Ready,			/* on a run queue */
	Running,
	Wakeme,			/* asleep on a Rendez */
	Queueing,		/* waiting for a QLock */
	Moribund,		/* finished; the scheduler frees it once off its stack */

	Npri	= 16,		/* priorities: 0 to 15, higher runs first */
	Prinorm	= 8,		/* a user process's */
	Primin	= 4,		/* what one that uses its whole slices sinks to */
	Prikproc = 13,		/* a kernel process's */
	Nerrlab	= 32,		/* waserror()s outstanding in one process */
	Nnote	= 32,		/* notes waiting for a process */
	NOTEMAX	= 128,		/* a note, with its 0 */
	ERRMAX	= 256,		/* an error string, with its 0 */
	KNAMELEN = 28,		/* a process's name */
	Maxmach	= 64,
	Maxproc	= 1024,		/* limit procs, for the first process's tree */
	Maxwait	= 128,		/* ends of children kept for await; more are dropped, as Plan 9's */
	Primax	= 11,		/* the highest priority pri N gives a user process */
};

/*
 * The user's half of an address space (docs/kernel.md, "The address
 * spaces", "Segments"). x86-64 and AArch64 alike.
 */
#define UTZERO	0x400000UL		/* text starts here; below is never mapped */
#define USEGTOP	0x700000000000UL	/* what exec's segments must stay under */
#define USTKTOP	0x7ffffffff000UL	/* the stack's top, where Tos is */
#define USTKSIZE (16*MB)		/* the stack's reservation */
#define UGSEGBASE USEGTOP		/* #g's segments go in [UGSEGBASE, UGSEGTOP), each at its own place */
#define UGSEGTOP (USTKTOP - USTKSIZE - PGSIZE)	/* below the stack's guard page */
#define Maxsemwait (100LL*365*86400*1000)	/* tsemacquire's longest, in ms: a century */

enum {
	/* Segment.type; the first four are also their places in Proc.seg */
	Stext	= 0,
	Sdata,
	Sbss,
	Sstack,
	Sshared,	/* segattach's: anonymous memory, never copy-on-write */
	Sphys,		/* a device's memory, at pa: the screen (segattach's "fb") */
	Sattach	= Sstack+1,	/* Proc.seg from here on: attached segments */
	Nattach	= 24,
	Nseg	= Sattach + Nattach,

	Ptesize	= 512,		/* pages in a Pte: 2 MB of address space */
	Rgrphash = 32,		/* chains in a rendezvous group */
	Stackcommit	= 256*KB,	/* a stack's commit when made; more is committed as it grows */

	/* what fault returns: 0 if the page is there now */
	Fbad	= -1,		/* not an address the process may use that way */
	Fnomem	= -2,		/* no frame, or no memory for tables */
	Fstack	= -3,		/* the stack can't grow: its commit would pass the limit */
	Fstacklimit	= -4,	/* the stack can't grow: a tree's limit mem would be passed */
};

struct Rendez {
	Lock	l;
	Proc	*p;		/* the one process asleep on it */
};

struct QLock {
	Lock	use;
	Proc	*head, *tail;	/* waiting for it, in order */
	int	locked;
};

struct Pte {
	Page	*pages[Ptesize];
};

/*
 * A segment: a range of the address space and the pages in it, found by
 * address through a two-level map. Pages appear as the process touches
 * them (zeros), or as exec puts them there. A page in more than one
 * segment (Page.ref > 1) is copy-on-write. A segment in more than one
 * process (ref > 1: text, RFMEM's data and BSS, attached ones) is the same
 * memory for all of them.
 */
struct Segment {
	Ref	ref;
	QLock	lk;		/* the map and the pages in it, for a fault or a change */
	int	type;
	uintptr	base, top;	/* [base, top), page-aligned */
	Pte	**map;		/* (top-base)/(Ptesize*PGSIZE) of them, rounded up */
	int	nmap;
	usize	ncommit;	/* pages it has committed: changed by segcommit and seguncommit */
	Plimit	*mtree;		/* the process tree they're counted in (limit mem); nil for the image cache's */
	Lock	semalock;
	Sema	*sema;		/* processes in semacquire on a word in it */
	int	named;		/* #g's: its place is kept until it goes (gsegfreed) */
	uintptr	pa;		/* Sphys: where base is; no map, no pages, nothing committed */
	int	prot;		/* and how it's mapped */
	void	(*freed)(Segment*);	/* and called as it goes */
};

/* a process waiting in semacquire, on its own kernel stack */
struct Sema {
	Rendez	r;
	long	*addr;
	int	waiting;	/* cleared by semrelease's wakeup */
	Sema	*next;
};

/* a rendezvous group (rfork's RFREND): the processes waiting in rendezvous, by tag */
struct Rgrp {
	Ref	ref;
	Lock	l;
	Proc	*hash[Rgrphash];
};

/* the top of a user's stack (docs/abi.md, "What a program starts with") */
struct Tos {
	u64	pid;
	u64	ucycles;	/* in user mode, in units of cyclefreq */
	u64	kcycles;	/* in the kernel for it */
	u64	cyclefreq;
};

/* a child that ended, waiting to be awaited */
struct Waitq {
	Waitq	*next;
	u64	cputicks;	/* the child's, with those of the children it waited for: the parent's to add to its own */
	u64	kticks;
	char	msg[ERRMAX + 64];	/* pid utime stime realtime 'msg' */
};

/*
 * A CPU. What's in it is that CPU's own, changed with interrupts off if a
 * handler changes it too. Others only read it, but for the page cache,
 * which has a lock, needsched, which they may set (schedwire), and the
 * counts, which a write to sysstat sets to 0 as they're counted.
 */
struct Mach {
	Mach	*self;		/* first: the architecture finds the rest of Mach through it */
	uintptr	kstack;		/* second: the top of up's kernel stack, where a system call's Ureg goes */
	uintptr	usp;		/* third: the user's stack pointer, kept there for a moment by system call entry */
	int	machno;
	Proc	*proc;		/* what this CPU is running: up */
	Label	sched;		/* the scheduler's loop, on this CPU's own stack */
	u64	cs;		/* for sysstat: context switches */
	u64	intr;		/* interrupts */
	u64	idle;		/* ticks that found nothing to run */
	u64	ticks;
	u64	syscalls;
	u64	faults;
	u64	tlbs;		/* TLB flushes it asked other CPUs for */
	u64	bigwaits;	/* times the big lock was held by another */
	u64	bigspin;	/* cycles spent waiting for it */
	int	needsched;	/* the slice is over: switch on the way back to user mode */
	int	uretdue;	/* a tick came in user mode: Tos is to be brought up to date */
	int	intrlevel;	/* in an interrupt handler */
	int	nilock;		/* ilocks held */
	u64	runstart;	/* cycles() when up was switched in, or began a new slice */
	Lock	pcl;
	Page	*pcache;	/* page.c: free single pages */
	int	npcache;
	void	*stack;		/* the scheduler's */
	void	*arch;		/* the architecture's */
};

#define m	(machp())
#define up	(m->proc)

extern Mach *machs[Maxmach];
extern u64 onlinecpus;		/* a bit a CPU that's running */
extern int ncpu;		/* how many */

enum {
	Fpsize	= 528,		/* the floating point and SIMD registers: x86's fxsave area (512), AArch64's (520) */
};

struct Proc {
	_Alignas(16) uchar fpstate[Fpsize];	/* the user's FP/SIMD registers while off the CPU */
	_Alignas(16) uchar fpnote[Fpsize];	/* and while a note handler runs */
	Label	sched;		/* where it carries on when switched back in */
	void	*kstack;	/* the top of its kernel stack */
	Mach	*mach;		/* the CPU it's on; nil once it's off every one */
	int	lastcpu;	/* the one it was on last, or -1 */
	int	wired;		/* the only one it may be on, or -1 */
	int	big;		/* it holds the big lock when it runs */
	Proc	*rnext;		/* on a run queue, or a QLock's queue */
	Proc	*next, *prev;	/* every process: procs */
	int	pid;
	int	parentpid;
	int	state;
	int	pri;		/* now: */
	int	basepri;	/* falls from this as it uses whole slices, and rises back when it waits */
	int	ranticks;	/* ticks that found it running since it last waited, or sank */
	u64	readyat;	/* ticks, when it was put on a run queue */
	char	*psstate;	/* why it's waiting, for ps: "Sleep", "Qlock"... */
	char	name[KNAMELEN];

	Lock	rlock;		/* sleep and wakeup: r and state together; the notes */
	Rendez	*r;		/* asleep on */
	int	notepending;	/* interrupts a sleep with Eintr */
	char	(*note)[NOTEMAX];	/* waiting, oldest first; made at the first */
	int	nnote;
	int	noteid;		/* the note group */
	uintptr	notify;		/* the handler, in user memory; 0 for none */
	int	notified;	/* in the handler: more notes wait, a fault ends it */
	uintptr	noteureg;	/* where the handler's Ureg is, for noted */
	char	lastnote[NOTEMAX];	/* the one being handled */
	Timer	alarm;		/* alarm's */

	Timer	timer;		/* tsleep's */
	Rendez	*trend;
	int	(*tfn)(void*);

	char	*sysname[2];	/* the system call's copies of the names it was given (validname) */
	Label	errlab[Nerrlab];	/* waserror */
	int	nerrlab;
	char	errstr[ERRMAX];

	int	kp;		/* a kernel process */
	void	(*kpfn)(void*);
	void	*kparg;
	u64	cputicks;	/* ticks it was running when the clock struck */

	Fgrp	*fgrp;		/* open files */
	Pgrp	*pgrp;		/* the namespace */
	Egrp	*egrp;		/* the environment (#e) */
	Rgrp	*rgrp;		/* rendezvous: the group it meets others in */
	Proc	*rendnext;	/* waiting in rendezvous: on its group's chain */
	uintptr	rendtag;
	uintptr	rendval;	/* what it offered, then what it was given */
	int	rendok;		/* its partner came */
	Chan	*slash;		/* its root, where / starts */
	Chan	*dot;		/* the current directory */

	QLock	seglock;	/* seg[] */
	Segment	*seg[Nseg];	/* the address space: Stext... */
	Page	*mmuroot;	/* the architecture's: the page tables' root, and */
	Page	*mmutables;	/* the tables under it, to be freed with the address space */
	int	newtlb;		/* its mappings are stale (a shared segment changed): forgotten when it next runs */
	Ureg	*ureg;		/* the user's registers, at the top of the kernel stack, while in the kernel */
	uintptr	tos;		/* where the Tos is in user memory */

	Proc	*parent;	/* nil for an orphan, and for a kernel process */
	Lock	exl;		/* waitq, nwait, nchild, parent of the children */
	Waitq	*waitq;		/* children that ended, for await */
	int	nchild;		/* children alive, that will be waited for */
	Rendez	waitr;		/* await, waiting for one */
	int	nowait;		/* RFNOWAIT: the parent doesn't wait for this one */
	Rendez	sleepr;		/* the sleep call's */
	vlong	starttime;	/* nsec() when made */
	u64	kticks;		/* ticks it was running in the kernel; cputicks counts all */
	u64	ccputicks;	/* the same two of the children it has waited for, and theirs */
	u64	ckticks;

	int	killed;		/* kill was posted: it ends on its way back to user mode */
	int	treekill;	/* by killtree: a child it makes before then is killed too */
	int	nwait;		/* waitq's length */
	Proc	*anc;		/* its nearest living ancestor, for killtree; nil for none */
	Plimit	*plimit;	/* the tree its children are counted in (limit procs) */
	Plimit	*pcharged;	/* the tree it is counted in itself, or nil */
	int	fdlimit;	/* limit fds */
	u64	devmask[2];	/* devices taken away, a bit per letter (0 to 127); inherited, only grows */
	int	nomount;	/* no mount, no #x names: inherited, never cleared */
};

/*
 * A process tree's limit procs and limit mem (docs/kernel.md, "Limits"):
 * the processes made in it, alive, and the pages its segments have
 * committed. A tree is within the one above it, and a new process or page
 * counts in each up to the top.
 */
struct Plimit {
	Ref	ref;
	Plimit	*outer;	/* the tree this one is within, or nil */
	int	max;
	int	n;
	int	owner;		/* the pid whose ctl made it */
	u64	mmax;		/* limit mem in bytes, or Nomemlimit */
	usize	mn;		/* pages committed by the segments counted in it and the trees within it */
};
#define Nomemlimit	(~0ULL)

/* proc.c */
extern Proc *procs;		/* every process, newest first */
extern int nproc;
Proc*	newproc(char *name);	/* not yet runnable; nil if there's no memory for it */
noreturn void	poweroff(void);	/* the machine, cleanly: up is a process */
noreturn void	reboot(void);
Proc*	kproc(char *name, void (*fn)(void*), void *arg);	/* nil if there's no memory for it */
noreturn void	pexit(char *msg);	/* this process ends; msg is its status, nil or "" for success */
Proc*	pidproc(int pid);	/* nil if there's none */
extern Proc *initproc;
int	krfork(int flags);	/* the child's pid, or 0 in the child */
int	kawait(char *buf, int n);
int	postnote(Proc*, char*);	/* -1 if it has too many waiting */
void	postnotepg(int noteid, char*);	/* to every process in a note group */
char*	procstate(Proc*);	/* the name of its state, for #p's status */
void	killtree(Proc*);	/* kill it and every descendant */
int	proclimit(Proc*);	/* its limit procs: the least of its tree's and those above */
void	setproclimit(Proc*, int);	/* lower it; error if that would raise it */
Plimit*	newplimit(Plimit *outer, int max, int owner);	/* nil if there's no memory */
void	putplimit(Plimit*);
u64	memlimit(Proc*);	/* its limit mem: the least of its tree's and those above; Nomemlimit for none */
void	setmemlimit(Proc*, u64);	/* lower it; error if that would raise it */
int	trysegcommit(Segment*, usize n, u64 *max);	/* n pages more: 0; -1 the machine's limit; 1 a tree's limit mem, *max */
void	segcommit(Segment*, usize n);	/* the same, or error */
void	seguncommit(Segment*, usize n);
void	segsettle(Segment*, Proc*);	/* made for it, counted in a tree it has since left for one within: moved in */
void	procflushseg(Segment*);	/* every other process holding it forgets its mappings */
int	segclash(Segment*, uintptr base, uintptr top);	/* would it, there, overlap a segment of any process holding it? */
int	procnth(int);		/* the pid of the i-th live process, newest first; 0 past the end */

/* segment.c, fault.c */
Segment*	newseg(int type, uintptr base, uintptr top, Plimit*);	/* counted in that tree (nil: none); error if no memory */
void	putseg(Segment*);
Segment*	dupseg(Segment*);	/* for rfork: its pages shared copy-on-write; error if there's no memory */
void	segunshare(Segment*, uintptr va);	/* va's page its own, for a write through the direct map; error if no frame */
Page**	segslot(Segment*, uintptr va, int alloc);	/* where va's Page goes; nil if not allocated and !alloc */
void	segresize(Segment*, uintptr top);	/* move its top; pages beyond it are freed; error if it can't be committed */
int	stackgrow(Segment*, uintptr va);	/* commit the stack down to va: as trysegcommit */
Segment*	seg(Proc*, uintptr va);	/* the segment holding va, or nil */
int	fault(uintptr va, int write, int exec);	/* make va present for up: 0, or Fbad... */
void	validaddr(uintptr va, usize len, int write);	/* error unless up may use it all */
char*	validname(uintptr va);		/* a copy of a user's string, until the call ends; error if it runs off its memory or Maxpath */
void	freenames(void);	/* the call has ended */
void	freesegs(Proc*);	/* every segment, and the page tables */
usize	segmemsize(Proc*);	/* its pages present in KB, for #p's status */
uintptr	ksegattach(int attr, char *class, uintptr va, usize len);	/* the address; error if it can't */
void	ksegdetach(uintptr va);
void	ksegfree(uintptr va, usize len);

/*
 * image.c: the image cache (docs/kernel.md, "Images: shared text"). An
 * executable's text, shared whole, and its data as read, which each exec
 * copies on write, kept by the file's device, tree and qid. The struct
 * is after Qid's.
 */
Image*	imageget(Chan*, int make);	/* the file's image, busy; nil if none and !make */
void	imageread(Image*, Chan*);	/* its segments, read from the file if not yet; error if they can't be */
void	imageput(Image*);	/* no longer busy */
int	imagereclaim(void);	/* drop the least recently used image no process runs: 1 if there was one */
int	imagestat(usize *npages, usize *nunused);	/* images cached, their pages, and those of images no process runs */

/* exec.c */
void	kexec(char *path, char **argv, int argc);	/* replace up's program; argv in kernel memory */

/* syscall.c */
long	dosyscall(u64 n, u64 *arg);	/* call n with its six arguments: the result, or -1 and up->errstr */
void	uret(Ureg*);		/* on the way back to user mode: switch if asked, end if killed; lets the big lock go */
int	uretdue(void);		/* is there anything for uret to do? */

/* sched.c */
noreturn void	schedinit(void);	/* this CPU's scheduler: run processes from now on */
void	sched(void);		/* give up the CPU; ready again first if it's to come back without a wakeup */
void	ready(Proc*);
void	yield(void);		/* let anything else ready run first */
int	anyready(void);		/* is a process waiting for this CPU? */
void	preempt(void);		/* interrupts off: should up give way to one that's ready? */
void	schedwire(Proc*, int cpu);	/* it may run only there; -1, anywhere */
void	schedtick(void);	/* the clock's */

/* rendez.c */
void	sleep(Rendez*, int (*cond)(void*), void *arg);	/* until cond(arg); error(Eintr) on a note */
void	tsleep(Rendez*, int (*cond)(void*), void *arg, u64 ms);	/* or until ms have passed */
void	tsleepkeep(Rendez*, int (*cond)(void*), void *arg, u64 ms);	/* the same, but no note or kill ends it */
void	waitms(u64);		/* no less, whatever comes */
Proc*	wakeup(Rendez*);	/* the process woken, or nil */
int	return0(void*);
void	qlock(QLock*);
void	qunlock(QLock*);
int	canqlock(QLock*);
Rgrp*	newrgrp(void);		/* error if there's no memory */
void	closergrp(Rgrp*);
uintptr	krendezvous(uintptr tag, uintptr val);	/* the partner's val; error(Eintr) on a note */
int	ksemacquire(long *addr, int block, long ms);	/* 1 if acquired, 0 if not (or timed out: ms > 0) */
long	ksemrelease(long *addr, long count);	/* the value after */

/*
 * error.c: errors (docs/kernel.md, "Errors in the kernel").
 *	if(waserror()){ undo; nexterror(); }  ...  poperror();
 * error(e) goes back to the newest waserror with up->errstr set to e.
 */
#define waserror()	setlabel(errlab())
#define poperror()	(up->nerrlab--)
Label*	errlab(void);
noreturn void	error(char*);
noreturn void	nexterror(void);
noreturn void	errorf(char *fmt, ...) __attribute__((format(printf, 1, 2)));
void	kstrcpy(char *to, char *from, int n);

/*
 * Files (docs/files.md). A Chan is a file the kernel has hold of: a place
 * in some device's tree, open or not. A Dev is a device: a small file
 * system in the kernel, named by a letter (#c, #R...).
 */

struct Qid {
	u64	path;		/* unique within the device */
	u32	vers;		/* changed by each write */
	u8	type;		/* QTDIR... */
};

/* image.c's */
struct Image {
	Image	*next;
	int	busy;		/* execs using it now; imagelock guards this and next */
	QLock	lk;		/* held while its segments are read */
	int	type;		/* the file's Chan: type, dev and qid (with its version) */
	u32	dev;
	Qid	qid;
	Segment	*text;		/* nil until read; the cache holds a reference */
	Segment	*data;		/* nil if it has none */
	uintptr	entry;
	uintptr	bss, ebss;	/* the BSS: [bss, ebss) */
};

enum {
	QTDIR	= 0x80,
	QTAPPEND = 0x40,
	QTEXCL	= 0x20,
	QTMOUNT	= 0x10,
	QTAUTH	= 0x08,
	QTFILE	= 0x00,

	/* open modes (docs/abi.md) */
	OREAD	= 0,
	OWRITE	= 1,
	ORDWR	= 2,
	OEXEC	= 3,
	OTRUNC	= 0x10,
	OCEXEC	= 0x20,
	ORCLOSE	= 0x40,
	OEXCL	= 0x1000,

	/* noted's argument */
	NCONT	= 0,
	NDFLT	= 1,

	/* rfork's flags (docs/abi.md) */
	RFNAMEG	= 1<<0,
	RFENVG	= 1<<1,
	RFFDG	= 1<<2,
	RFNOTEG	= 1<<3,
	RFPROC	= 1<<4,
	RFMEM	= 1<<5,
	RFNOWAIT = 1<<6,
	RFCNAMEG = 1<<10,
	RFCENVG	= 1<<11,
	RFCFDG	= 1<<12,
	RFREND	= 1<<13,
	RFNOMNT	= 1<<14,

	/* bind and mount (docs/abi.md) */
	MREPL	= 0,
	MBEFORE	= 1,
	MAFTER	= 2,
	MORDER	= 3,
	MCREATE	= 4,
	MCACHE	= 16,		/* accepted, and means nothing until there's a cache */

	Maxmount = 4096,	/* members of every union in one namespace (docs/kernel.md, "Limits") */

	/* Chan.flag */
	COPEN	= 1<<0,		/* open: read and write may be called */
	CRCLOSE	= 1<<1,		/* removed when the last reference goes */
	CCEXEC	= 1<<2,		/* closed by exec */
	CMSG	= 1<<3,		/* a 9P connection: a write on a closed pipe is an error, not a note */

	/* what namec is asked to do with the name */
	Aaccess	= 0,		/* walk to it: stat, chdir, exec */
	Aopen,
	Acreate,
	Aremove,
	Amount,		/* walk to it, but not into what's mounted on it */

	Maxpath	= 1023,		/* bytes in a path */
	Maxelem	= 255,		/* in one element of it */
	Maxfd	= 1024,		/* open files a process may have (limit fds) */
	STATFIXLEN = 49,	/* a stat record with every string empty, its size included (9P2000) */
	Maxdirrec = STATFIXLEN + Maxelem + 3*64,	/* the largest a device of the kernel makes (dirout) */
	DEVDOTDOT = -1,		/* Devgen's index for the parent directory */
};

/* permission bits beyond 0777: above INT_MAX, so not an enum (see docs/log.md, N2) */
#define DMDIR		0x80000000U
#define DMAPPEND	0x40000000U
#define DMEXCL		0x20000000U
#define DMTMP		0x04000000U

/* a stat record, unpacked: 9P2000's fields */
struct Dir {
	u16	type;
	u32	dev;
	Qid	qid;
	u32	mode;
	u32	atime;
	u32	mtime;
	vlong	length;
	char	*name;
	char	*uid;
	char	*gid;
	char	*muid;
};

struct Chan {
	Ref	ref;
	int	type;		/* its Dev: an index in devtab */
	u32	dev;		/* which of the device's trees, for a device that has several */
	Qid	qid;
	int	mode;		/* OREAD... once open */
	int	flag;		/* COPEN... */
	vlong	offset;		/* where read and write go when not told */
	char	*name;		/* the name it was reached by, for fd2path */
	Chan	*mtpt;		/* in a mounted tree: what it's mounted on, so .. can climb out */
	Chan	*mroot;	/* in a mounted tree: the member it came in through, where .. climbs back out */
	Mhead	*umh;		/* the root of a mounted tree: the mount point, whose union it walks */
	QLock	umq;		/* ur, for processes sharing the Chan */
	Uread	*ur;		/* reading that union: where it has got to */
	int	dri;		/* reading a directory: the next entry */
	void	*aux;		/* the device's */
	u32	fid;		/* in a mounted tree (#M): the 9P fid */
	char	*spec;		/* the root of a mounted tree: mount's aname */
};

/*
 * A device's functions. walk returns a new Chan for the file name in
 * directory c, or nil if there's no such file; walk(c, nil) is a copy of c,
 * and walk(c, "..") its parent (itself at the device's root).
 */
struct Dev {
	Rune	dc;
	char	*name;
	int	nobig;			/* read and write have locks of their own: they don't need the big lock */
	void	(*reset)(void);		/* at boot, before processes */
	void	(*init)(void);		/* at boot, in process context */
	Chan*	(*attach)(char *spec);
	Chan*	(*walk)(Chan*, char *name);
	int	(*stat)(Chan*, uchar*, int);
	Chan*	(*open)(Chan*, int mode);
	void	(*create)(Chan*, char *name, int mode, u32 perm);
	void	(*close)(Chan*);
	long	(*read)(Chan*, void*, long, vlong);
	long	(*write)(Chan*, void*, long, vlong);
	void	(*remove)(Chan*);
	int	(*wstat)(Chan*, uchar*, int);
	void	(*shutdown)(void);	/* the machine is ending: what's held put on the disk */
};

extern Dev *devtab[];		/* devtab.c: every device, ending with nil */
extern char eve[];		/* the owner (D7): what every file's uid is */

/* a device's table of files in a directory, for the dev* functions below */
struct Dirtab {
	char	name[KNAMELEN];
	Qid	qid;
	vlong	length;
	u32	perm;
};
typedef int Devgen(Chan*, char *name, Dirtab*, int ntab, int i, Dir*);	/* -1 past the end, 0 nothing at i, 1 *dp filled */

/* dev.c: what most devices do the same way */
void	devreset(void);		/* each device's reset, at boot */
void	devinit(void);		/* each device's init, from the first process */
void	devshutdown(void);	/* each device's shutdown, as process 1 ends */
int	devno(Rune dc);		/* devtab index, or -1 */
Chan*	devattach(Rune dc, char *spec);
Chan*	devclone(Chan*);
Chan*	devwalk(Chan*, char*, Dirtab*, int, Devgen*);
int	devstat(Chan*, uchar*, int, Dirtab*, int, Devgen*);
long	devdirread(Chan*, char*, long, Dirtab*, int, Devgen*);
Chan*	devopen(Chan*, int, Dirtab*, int, Devgen*);
void	devcreate(Chan*, char*, int, u32);
void	devremove(Chan*);
int	devwstat(Chan*, uchar*, int);
void	devdir(Chan*, Qid, char*, vlong, char*, u32, Dir*);
Devgen	devgen;
long	readstr(vlong off, char *buf, long n, char *str);

/* parse.c: the ctl grammar (docs/files.md) */
int	tokenize(char *s, char **f, int nf);	/* words, rc-quoted, in place: how many, nf+1 for too many; error if a quote isn't closed */
void	ctlwrite(Chan*, void *buf, long n, void (*fn)(void *arg, int nf, char **f, char *line), void *arg);	/* each command to fn; help noted */
long	ctlread(Chan*, void *buf, long n, vlong off, char *state, char *help);	/* the state, or the help if it was asked for */
long	readnum(vlong off, char *buf, long n, vlong val, int width);
uint	convD2M(Dir*, uchar*, uint);	/* a stat record; 0 if it won't fit (BIT16SZ if not even its size) */
uint	sizeD2M(Dir*);
uint	dirout(Dir*, uchar*, uint);	/* convD2M into the user's memory, by way of the kernel's */
int	statcheck(uchar*, uint);	/* 0 if a well-made stat record of exactly that many bytes */
void	nullstat(uchar*);	/* the record, STATFIXLEN bytes, that leaves everything as it is: fsync's */
int	isnullstat(uchar*, uint);
int	openmode(int);		/* OREAD... from what open was given; error if it's nonsense */

/*
 * The namespace (docs/files.md, "Namespaces"; ns.c). A Pgrp is a list of
 * mount points; each covers a file (matched by device and qid) with a
 * union of members, tried in order. A Union is never changed once made:
 * bind and unmount make a new one and swap it in, so a walk or a read can
 * hold one while it waits without holding a lock.
 */
struct Mount {
	Chan	*to;		/* never itself a union: binding one copies its members */
	int	flag;		/* MCREATE */
};

struct Union {
	Ref	ref;
	int	n;
	Mount	member[];
};

struct Mhead {
	Ref	ref;		/* the Pgrp's, and each Chan's umh */
	Lock	l;		/* u */
	Mhead	*next;		/* in the Pgrp, oldest first */
	Chan	*from;		/* covered */
	Union	*u;		/* nil once unmounted */
};

/* reading a union directory: each member's entries in turn, a name once */
struct Uread {
	Union	*u;
	int	i;		/* the member being read */
	Chan	*c;		/* it, open */
	char	*seen;		/* names given so far, each ended by a 0 */
	usize	nseen;
	usize	maxseen;
};

struct Pgrp {
	Ref	ref;
	Lock	l;		/* mnt, for lookups */
	QLock	ql;		/* bind and unmount, one at a time, and reading ns */
	Mhead	*mnt;
	int	nmount;		/* members of every union in it, up to Maxmount */
};

struct Fgrp {
	Ref	ref;
	Lock	l;
	Chan	**fd;
	int	nfd;		/* fd's size */
	int	maxfd;		/* the highest in use, or -1 */
};

/* everyone's environment (devenv.c): the variables behind #e */
struct Env {
	Env	*next;
	char	*name;
	char	*val;		/* len bytes, which may include 0s */
	long	len;
	u32	id;		/* its qid path in #e */
};

struct Egrp {
	Ref	ref;
	Lock	l;
	Env	*ent;		/* the variables, newest first */
	u32	nextid;
};

/* chan.c */
Chan*	newchan(void);
void	cclose(Chan*);
char*	kstrdup(char*);		/* a copy in the heap; error if there's no memory */
void	chanfree(Chan*);
Chan*	cclone(Chan*);
Chan*	namec(char *name, int amode, int omode, u32 perm);
int	eqchan(Chan*, Chan*);	/* the same file: device, tree and qid path */
Chan*	walk1(Chan*, char *elem);	/* one step, through mounts; nil if there's no such file */

/* ns.c: namespaces */
Pgrp*	newpgrp(void);
Pgrp*	duppgrp(Pgrp*);
void	closepgrp(Pgrp*);
void	putmhead(Mhead*);
Union*	getunion(Mhead*);	/* its union, with a reference; nil once unmounted */
void	putunion(Union*);
Chan*	domount(Chan*);		/* c, or the root of what's mounted on it; c is used up either way */
Chan*	unionwalk(Chan*, char*, Chan **mroot);	/* a walk from a mount's root, each member in turn; *mroot the member it was found in */
Chan*	createdir(Chan*);	/* where a create in this mount's root goes; error if nowhere */
long	unionread(Chan*, void*, long, vlong);
void	unionrewind(Chan*);
void	urfree(Uread*);
void	cmount(Chan *new, Chan *old, int flag);	/* the kernel's bind */
void	cunmount(Chan *new, Chan *old);
int	kbind(char *new, char *old, int flag);
int	kmount(int fd, int afd, char *old, int flag, char *spec);
int	kunmount(char *new, char *old);
long	nsread(Proc*, char*, long, vlong);	/* #p's ns: the binds that make p's namespace */
int	devallowed(Proc*, Rune dc);	/* may p attach #dc? (devmask, nomount) */
int	devunmasked(Proc*, Rune dc);	/* is #dc outside p's device mask? */

/* devseg.c: #g */
Segment*	newphysseg(uintptr base, uintptr pa, usize len, int prot, void (*freed)(Segment*));	/* a device's memory */
Segment*	gsegattach(char *name, uintptr va, usize len);	/* the named segment, referenced; nil if none; error if refused */
void	gsegfreed(Segment*);	/* putseg: a #g segment's last reference has gone */

/* devsrv.c */
int	srvpostname(Chan*, char *buf, int n);	/* #s/name if a post holds the Chan, for ns; 0 if none */

/* mnt.c: #M, the 9P client */
Chan*	mntattach(Chan *conn, char *spec);	/* the root of the tree conn's server gives for spec */
Chan*	mntconn(Chan*);		/* the connection a mounted tree's Chan is served over */
u32	mntversion(Chan *conn, u32 msize, char *version);	/* fversion: the msize agreed; version becomes the one agreed (16 bytes) */

/* sysfile.c: the file calls, on kernel or checked user pointers */
Fgrp*	newfgrp(void);
Fgrp*	dupfgrp(Fgrp*);
void	closefgrp(Fgrp*);
int	newfd(Chan*);
Chan*	fdtochan(int fd, int mode);
int	kopen(char*, int);
int	kcreate(char*, int, u32);
int	kclose(int);
long	kpread(int, void*, long, vlong);
long	kpwrite(int, void*, long, vlong);
vlong	kseek(int, vlong, int);
vlong	chanlen(Chan*);		/* its file's length, from a stat */
int	kstat(char*, uchar*, int);
int	kfstat(int, uchar*, int);
int	kdup(int, int);
int	kchdir(char*);
int	kfd2path(int, char*, int);
int	kremove(char*);
int	kwstat(char*, uchar*, int);
int	kfwstat(int, uchar*, int);
void	kpipe(int fd[2]);

/* devenv.c: the environment (#e) */
Egrp*	newegrp(void);
Egrp*	dupegrp(Egrp*);
void	closeegrp(Egrp*);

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
void	conswrite(char*, int);		/* #c/cons: to the console only, not kmesg */
int	conslock(void);			/* the console's lock; what consunlock gets back */
void	consunlock(int);
void	consseize(void);
extern int conscol;		/* the column the next character goes in, counting from 0 */
int	colafter(int col, char *s, int n);	/* the column after s has been written from col */
long	kmesgread(char *buf, long n, u64 off);
long	kmesgfrom(char *buf, long n, u64 *at);
extern void (*consscrollfn)(int);	/* set by a console that keeps scrollback */
void	consscroll(int dir);		/* back (-1) or forward (1) half a screen; 0: to the newest */
enum {
	/* consflush */
	Ctick,		/* from the tick: what has changed is due to be painted */
	Cpaint,		/* paint what's due, interrupts on: a process on its way to user mode, the idle loop */
	Csync,		/* paint now, and at each write from now on: a panic, the machine's end */
};
enum {
	/* consdue */
	Cpaintidle = 1,	/* a change to paint: by the idle loop */
	Cpaintnow,	/* one that has waited long enough: by a process too, on its way to user mode */
};
extern int consdue;
extern int conspainting;	/* a CPU is painting it */
extern void (*consflushfn)(int);	/* set by a console that paints later than it's written */
void	consflush(int how);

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
typedef struct Tty Tty;			/* a terminal */
extern Tty *constty;			/* the console */
Tty*	ttyalloc(void (*out)(void *arg, char*, int), void *arg, int *col);	/* echo goes to out, which keeps *col; nil: no memory */
void	ttyinput(Tty*, Rune);
void	ttyserial(Tty*, uchar);
void	ttyflush(Tty*);			/* forget what's typed and not read */
void	ttyopen(Tty*);			/* up opens it to read: ^C posts interrupt to its note group from now on */
long	ttyread(Tty*, char *buf, long n);	/* a line, or part of one; 0 at end of input; error(Eintr) if interrupted */
void	ttyctl(void *tty, int nf, char **f, char *line);	/* rawon, rawoff, echo on|off, history on|off: for ctlwrite */
int	ttyctlread(Tty*, char *buf, int n);	/* the settings */
extern char ttyhelp[];

/*
 * devuart.c: #t, the serial lines. A driver fills in what it knows of each
 * and gives it to uartadd at boot. start and set are called with l held (or,
 * on the console's line, the console's lock).
 */
enum {
	Uartin	= 4096,		/* bytes come and not read */
	Uartout	= 2048,		/* written and not sent */
};
typedef struct Uartfmt Uartfmt;
struct Uartfmt {
	int	baud;		/* 0: not known */
	int	bits;		/* 5 to 8 */
	int	parity;		/* 'n', 'e' or 'o' */
	int	stop;		/* 1 or 2 */
};
typedef struct Uart Uart;
struct Uart {
	/* the driver's */
	int	n;		/* eiaN */
	int	console;	/* the console is on it */
	Uartfmt	fmt;
	void	(*start)(Uart*);		/* there's something to send: take it with uartout, now or at an interrupt */
	int	(*set)(Uart*, Uartfmt*);	/* speed and format; -1 if it can't */
	void	(*signals)(Uart*, char*, int);	/* the modem's signals that are on, a blank before each */
	u64	overrun, framing, parity, breaks;

	/* devuart.c's */
	Lock	l;		/* the rings, nraw and nterm */
	uchar	ibuf[Uartin];
	uint	ir, iw;
	uchar	obuf[Uartout];
	uint	or, ow;
	u64	in, out, dropped;
	Rendez	irz, orz;	/* rl's holder, waiting for a byte; wl's, for room */
	QLock	rl, wl;
	int	nraw, nterm;	/* how many have it open: as bytes, as a terminal */
	Tty	*tty;
	int	col;
};
void	uartadd(Uart*);
void	uartin(Uart*, uchar);	/* a byte came; l isn't held */
int	uartout(Uart*);		/* the next to send, or -1; l is held */

/*
 * kbd.c: the keyboard layer. A driver reports each key going down or up;
 * a key's number is its PC scan code (set 1), with 0x80 added for the keys
 * that send an 0xE0 prefix.
 */
void	kbdkey(int key, int down);
int	kbdnamed(char *name, int n);	/* the key with that name, of n bytes, or -1 */
void	kbdopen(void);			/* #c/kbd: take the keyboard from the console */
void	kbdclose(void);
int	kbdread(char *buf, int n);	/* the next event as a line: "d a A", "u a" */

/*
 * pci.c: the PCI functions found at boot, in address order. bdf is
 * bus<<8 | device<<3 | function; each mem[] with a size is a window a BAR
 * asks for, in memory or (io) I/O space.
 */
struct Pcidev {
	u32	bdf;
	u16	vid, did;	/* vendor, device */
	u8	ccrb, ccru, ccrp;	/* class, subclass, programming interface */
	u8	rid;		/* revision */
	u8	hdr;		/* header type: 0 a device, 1 a bridge */
	struct {
		u64	bar;
		u64	size;
		u8	io;
	} mem[6];
	char	*driver;	/* the driver that has it, or nil */
	char	*intr;		/* how its interrupt comes, "msi", "msix" or "intx", once enabled; nil before */
	Pcidev	*next;
};
extern Pcidev *pcilist;
extern int npci;
void	pciinit(void);		/* find them all, once, at boot, and offer each to the drivers */
int	pcicap(Pcidev*, int id);	/* where capability id is in its configuration space, or -1 */
int	pciintrenable(Pcidev*, void (*f)(Ureg*, void*), void *arg, char *name);	/* by MSI-X or MSI; -1 if neither */
int	pcilineenable(Pcidev*, void (*f)(Ureg*, void*), void *arg, char *name);	/* by INTx, a line that may be shared: f has the device let go of it; -1 if that isn't known */
void	pcienable(Pcidev*);	/* decode its BARs, memory and I/O; INTx off */
void	pcimaster(Pcidev*, int on);	/* let it use memory (DMA), or stop it */

/*
 * A PCI driver: probe looks at a function no driver has yet and, if it's
 * the driver's, starts it and sets p->driver. The architecture lists the
 * drivers it's built with in pcidrivers, ending with a nil probe.
 */
typedef struct Pcidrv Pcidrv;
struct Pcidrv {
	void	(*probe)(Pcidev*);
};
extern Pcidrv pcidrivers[];

/*
 * devsd.c: #S, the disks (docs/storage.md). A driver fills in an SDunit
 * for each disk it finds and gives it to sdadd. bio reads (or writes)
 * nsec whole sectors at sector sec into (from) buf, which is kernel memory,
 * physically contiguous, and at most Sdmaxio bytes; it calls error() if
 * the disk fails, and may sleep. A disk that can say what it is and how it
 * does has identify and smart, which ask it nothing else: there's no way
 * through #S to give a disk a command of one's own (docs/storage.md,
 * "What a disk says of itself").
 */
typedef struct SDunit SDunit;
typedef struct SDpart SDpart;
enum {
	Sdmaxio	= 64*KB,
	Npart	= 16,		/* partitions a disk; the rest are left out */
	Sdidlen	= 512,		/* what identify gives: ATA's IDENTIFY DEVICE */
	Sdsmartlen = 512+512+2,	/* and smart: its data, its thresholds, and the two bytes of its verdict */
};
struct SDpart {
	char	name[KNAMELEN];	/* esp, hearth, p3 */
	uvlong	start, end;	/* sectors, end not included */
	int	slot;		/* its entry in the table, from 1 */
	u32	vers;		/* another whenever it isn't where it was: files opened before fail */
};
struct SDunit {
	char	name[KNAMELEN];	/* sdV0: the controller's letter and the unit's number */
	char	model[64];
	uvlong	sectors;
	u32	secsize;
	int	rdonly;		/* the device refuses writes, whatever ctl says */
	void	(*bio)(SDunit*, int write, void *buf, u32 nsec, uvlong sec);
	void	(*flush)(SDunit*);	/* what's been written out of the device's cache, or error(); nil if it keeps none */
	void	(*identify)(SDunit*, uchar*);	/* Sdidlen bytes, asked for now, or error(); nil if it has none to give */
	void	(*smart)(SDunit*, uchar*);	/* Sdsmartlen, the same */
	void	*ctlr;		/* the driver's */

	/* devsd.c's */
	QLock	lk;		/* one request at a time; writable; the partitions */
	int	writable;
	int	unflushed;	/* written since the last flush */
	u32	n;		/* its number in #S, never another's */
	Ref	ref;		/* the table's, and each call's that's using it */
	void	*file;		/* it was attached: devsd.c's Filedisk */
	char	*path;		/* and the file's name as it was */
	SDpart	part[Npart];
	int	npart;
	int	partsread;	/* part is the table's, read when the disk is first looked at */
	u32	partvers;	/* the last vers given to one of part */
};
int	sdadd(SDunit*);		/* -1 if #S has no room for more */
SDunit*	sdfind(char *name);	/* the disk called name, or nil */
void	sdreadparts(SDunit*);	/* sdpart.c: with u->lk held */
long	pciread(char *buf, long n, vlong off);	/* #P/pci */

/*
 * bcache.c: the block cache (docs/storage.md). A Bdev is a file read and
 * written as a disk of 4 KB blocks (a partition of #S). bread gives one of
 * its blocks, locked and read; bget the same unread, for a block about to
 * be written whole. The holder gives it back with brelse, bdwrite (to be
 * written later) or bwrite (written now). Each calls error() if it can't.
 * bsync and bdevclose wait for every dirty block of the device, held ones
 * too: a process holding a Buf mustn't call them. bpin gives a block back
 * changed but not to be written until a bdwrite or bwrite (a journal's
 * metadata before its transaction commits); bdiscard gives it back
 * forgotten, pinned or not. bahead reads blocks that will be wanted, those
 * next to each other at once; it never fails, and may do nothing.
 */
typedef struct Bdev Bdev;
typedef struct Buf Buf;
enum {
	Bsize	= 4096,
	Bvalid	= 1,		/* data is the block's */
	Bdirty	= 2,		/* and the disk doesn't have it yet */
	Bpinned	= 4,		/* nor may it yet: not dirty, not on the dirty list */
	Nbcluster = Sdmaxio/Bsize,	/* blocks next to each other written, or read ahead, at once */
};
struct Bdev {
	Chan	*c;
	uvlong	nblock;
	u64	nread, nwrite;	/* blocks moved, since it was opened */
	u64	nio;		/* transfers that moved them */
	int	unflushed;	/* written since the file was last flushed */
	QLock	flk;		/* a flush under way */
	int	nerr;		/* writes behind that failed since the last bsync */
	char	err[ERRMAX];	/* the first of them */

	/* bcache.c's, under its lock */
	Buf	*dhead, *dtail;	/* its dirty blocks, oldest first */
	usize	ndirty;
	u32	nref;		/* refs on its blocks */
	int	closing;	/* no more blocks may be had */
	Bdev	*next;
};
struct Buf {
	Bdev	*dev;
	uvlong	no;
	uchar	*data;		/* Bsize bytes */
	QLock	lk;		/* held by whoever bread gave it to */
	int	checked;	/* the holder's: what a file system checked data as (bcache sets 0 when data isn't that any more) */

	/* bcache.c's, under its lock */
	int	flags;
	u32	ref;		/* the holder and those waiting for it */
	Page	*page;
	Buf	*hnext;
	Buf	*next, *prev;	/* most recently used first */
	Buf	*dnext, *dprev;	/* its device's dirty list */
	u64	dseq;		/* when it was put there: higher is later */
};
extern usize bdirtymax;		/* dirty blocks allowed; past it bdwrite writes at once */
extern int kflushoff;		/* for tests: kflush leaves dirty blocks be */
Bdev*	bdevopen(Chan*);	/* takes a reference to the Chan */
void	bdevclose(Bdev*);	/* writes what's dirty and forgets its blocks; error if one is held */
Buf*	bread(Bdev*, uvlong no);
Buf*	bget(Bdev*, uvlong no);
void	bahead(Bdev*, uvlong no, int n);
void	brelse(Buf*);
void	bdwrite(Buf*);
void	bwrite(Buf*);
void	bpin(Buf*);
void	bdiscard(Buf*);
void	bsync(Bdev*);		/* its dirty blocks on the disk itself; error if a write since the last bsync failed */
usize	bcachereclaim(usize n);	/* give back up to n pages, least recently used first: how many */
usize	bcachestat(usize *nbuf, usize *ndirty);	/* how many could be given back */

/* random.c */
void	randominput(u64);	/* something nobody outside can know all of: at each interrupt */
void	randomread(uchar *buf, usize n);	/* into the kernel's memory */
void	chachablock(u32 *key, u32 counter, u32 *nonce, u32 *out);

/* devkern.c */
void	proftick(Ureg*);	/* the clock's */

/* mouse.c: the pointer, which #m serves */
enum {
	/* buttons, as Plan 9 counts them */
	Bleft	= 1,
	Bmiddle	= 2,
	Bright	= 4,
	Bup	= 8,		/* the wheel, a notch: down and up again at once */
	Bdown	= 16,
};
void	mousetrack(int dx, int dy, int buttons);	/* a relative device has moved; dy grows down the screen */
void	mouseabs(int x, int y, int max, int buttons);	/* an absolute one is at x, y of 0 to max each way */
void	mousewheel(int notches);	/* up is positive */
void	mouseto(int x, int y);		/* put it there */
int	mouseread(char *buf, int n);	/* "m x y buttons", waiting for a change */
void	mouseflush(void);		/* forget changes not yet read */
void	mousewhere(int *x, int *y);
int	mousectl(int nf, char **f);	/* pointerctl: -1 if it isn't a command */
int	mousectlread(char *buf, int n);

/* a bitmap font: one cell size, glyphs sorted by rune (build/ARCH/gen/font.c) */
struct Font {
	int	width, height;
	int	nglyph;
	const Rune	*runes;
	const uchar	*bits;	/* per glyph, height rows of (width+7)/8 bytes */
};
extern Font font8x16, font16x32;

/* drivers */
void	uartinit(void);			/* drivers/uart16550.c, pl011.c: the console's line, as early as can be */
void	fbconsinit(Fbinfo*);		/* drivers/fb.c */
void	fbconsinit2(void);		/* once there's a heap: scrollback */
void	fbaway(int);			/* the console draws nothing (1), or has the screen back (0) */
Fbroom*	fbroom(int w, int h);		/* what the console wants for a screen of that size; nil if there isn't the memory, or it's no size for one */
void	fbroomfree(Fbroom*);
void	fbnewmode(Fbinfo*, Fbroom*);	/* the screen is this now, 32 bits a pixel or as it was: the console laid out again, in that */
void	fbredraw(void);			/* something has drawn on the screen: the console is painted whole */
void	fbcursor(uchar *img, int size);	/* the console's mouse cursor: size 16 or 32, Plan 9's image; 0 for none */
void	fbcursormoved(void);		/* the pointer has */
void	fbsize(int *w, int *h);		/* the screen in pixels; 0 by 0 if there is none */

/*
 * The screen (devfb.c): the framebuffer the boot path left, until a driver
 * that can do more has it. mode changes it, filling in *fb, or says why
 * not; flush says what's been drawn, to one that must be told (now: at
 * once, by spinning, the machine being at its end).
 */
typedef struct Screen Screen;
struct Screen {
	Fbinfo	fb;
	char	*driver;	/* for fbctl: "boot", or the driver */
	int	ram;		/* ordinary memory: cached */
	char*	(*mode)(int w, int h, int bpp, Fbinfo *fb);
	void	(*flush)(int x, int y, int w, int h, int now);
	void	(*blank)(int on);
	int	blanked;
};
extern Screen screen;
Segment*	fbsegattach(uintptr va, usize len);	/* devfb.c: for segattach's "fb", at va; error if it can't be had */
usize		fbseglen(void);		/* and how long it would be; 0 if there's no screen */

/*
 * devaudio.c: #A (docs/graphics.md, "Audio"). A driver gives it ring, which
 * its hardware plays round and round: nfrag fragments of frag bytes, signed
 * 16-bit little-endian stereo, frag a multiple of 4. It calls audiointr when
 * it may have finished a fragment. start plays the ring from its beginning at
 * a rate it has (a bit of rates for each of audiorates[]), or returns -1; pos
 * is where in the ring it's playing. volume (0 to 100) and setout (an index of
 * outs) return nil or why not; the driver sets out, the output to begin with.
 * All but pos and audiointr are called with a process, one at a time.
 *
 * A device that copies what it plays out of buffers it's given, instead of
 * playing the ring where it is (virtio-sound), has no pos: the driver calls
 * audiotake for each fragment as it gives one, from start on. tail is how many
 * fragments of silence the device is given after the last written before it's
 * stopped: what it has taken but not yet played, which stopping would lose.
 */
enum {
	Naudiorates	= 11,
	Maxaudioouts	= 4,
};
typedef struct Audio Audio;
struct Audio {
	char	*name;
	void	*ctlr;
	uchar	*ring;
	int	nfrag;
	usize	frag;
	u32	rates;
	char	*outs[Maxaudioouts];	/* "speaker", "headphone", "line"; nil after the last */
	int	out;
	int	(*start)(Audio*, int rate);
	void	(*stop)(Audio*);
	int	tail;
	usize	(*pos)(Audio*);		/* nil: the driver calls audiotake */
	char*	(*volume)(Audio*, int pct);
	char*	(*setout)(Audio*, int i);
};
extern int audiorates[Naudiorates];
int	audioadd(Audio*);	/* #A plays it; -1 if it has one already, or it won't be set up */
void	audiointr(Audio*);
void	audiotake(Audio*, uchar *buf);	/* the next fragment, into buf */
