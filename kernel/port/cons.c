#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * The kernel's console: everything printed goes to kmesg and to each
 * output a driver has added (the serial line, the framebuffer).
 * kmesg is a ring of the last Kmesgsize bytes; #c/kmesg will read it.
 *
 * lastlog (docs/kernel.md, "Debugging the kernel"): kmesg lives in a piece
 * of physical memory that page.c chooses the same way on every boot and
 * keeps out of the allocator (kmesgpa). A warm reset doesn't clear RAM, so
 * the ring found there at boot, if it has our mark, is what the boot before
 * printed, its panic included. It's copied aside before this boot's kmesg
 * takes the place over. Firmware is free to have written on it in between:
 * the mark and the count are all that's checked, so a damaged log shows as
 * damaged text, and a cold boot as no log.
 *
 * Output is made holding the console's lock, with interrupts off, so that
 * neither a handler that prints nor another CPU can land in the middle of
 * the framebuffer console's own work. The CPU that has the lock may take
 * it again: what it calls may print (a UBSan report).
 */

enum {
	Ncons	= 4,
	Tab	= 8,
};

#define Kmesgmagic	0x676f6c206863726fULL	/* "orch log", little-endian */

typedef struct Kmesg Kmesg;
struct Kmesg {
	u64	magic;
	u64	w;		/* bytes ever written; the newest is buf[(w-1) % Kmesgsize] */
	char	buf[Kmesgsize];
};

_Static_assert(sizeof(Kmesg) <= Kmesgspace, "kmesg must fit the memory page.c keeps for it");

static void (*consout[Ncons])(char*, int);
static int ncons;

static Kmesg early;		/* until lastloginit: what is printed before memory is set up */
static Kmesg *kmesg = &early;

static char *last;
static usize nlast;

int conscol;			/* where on its line the next character goes, counting from 0: the line discipline asks */
void (*consscrollfn)(int);
void (*consflushfn)(int);

static u32 conskey;
static int consowner = -1;	/* the CPU that has it */
static int consdepth;

int
conslock(void)
{
	int s, me;

	s = splhi();
	me = machs[0] != nil ? m->machno : 0;
	if(__atomic_load_n(&consowner, __ATOMIC_RELAXED) != me){
		while(__atomic_exchange_n(&conskey, 1, __ATOMIC_ACQUIRE))
			archpause();
		__atomic_store_n(&consowner, me, __ATOMIC_RELAXED);
	}
	consdepth++;
	return s;
}

void
consunlock(int s)
{
	if(--consdepth == 0){
		__atomic_store_n(&consowner, -1, __ATOMIC_RELAXED);
		__atomic_store_n(&conskey, 0, __ATOMIC_RELEASE);
	}
	splx(s);
}

/* the other CPUs are stopped (a panic, the end): whoever had the console's lock won't be letting it go */
void
consseize(void)
{
	consdepth = 0;
	consowner = -1;
	conskey = 0;
}

void
consadd(void (*puts)(char*, int))
{
	if(ncons < Ncons)
		consout[ncons++] = puts;
}

/* the column after s, n bytes of it, has been written from column col */
int
colafter(int col, char *s, int n)
{
	for(int i = 0; i < n; i++){
		switch(s[i]){
		case '\n':
		case '\r':
			col = 0;
			break;
		case '\b':
			if(col > 0)
				col--;
			break;
		case '\t':
			col = (col + Tab) & ~(Tab-1);
			break;
		default:
			if((s[i] & 0xc0) != 0x80)	/* not the middle of a rune */
				col++;
		}
	}
	return col;
}

static void
output(char *s, int n)
{
	conscol = colafter(conscol, s, n);
	for(int i = 0; i < ncons; i++)
		consout[i](s, n);
}

void
consputs(char *s, int n)
{
	int x;

	x = conslock();
	for(int i = 0; i < n; i++)
		kmesg->buf[kmesg->w++ % Kmesgsize] = s[i];
	output(s, n);
	consunlock(x);
}

void
conswrite(char *s, int n)
{
	int x;

	x = conslock();
	output(s, n);
	consunlock(x);
}

void
consscroll(int dir)
{
	int x;

	x = conslock();
	if(consscrollfn != nil)
		consscrollfn(dir);
	consunlock(x);
}

/*
 * The framebuffer console paints later than it's written (drivers/fb.c):
 * the tick makes a change due (Ctick), and the idle loop paints it
 * (Cpaint), or a process on its way back to user mode (uret) if it has
 * waited a while, so a burst of writes costs one paint and a slow screen
 * never holds up the clock. A
 * panic, and the machine's end, paint at once and from then on at each
 * write (Csync), since no tick or process may come to do it.
 */
int consdue;
int conspainting;

void
consflush(int how)
{
	if(consflushfn != nil)
		consflushfn(how);
}

/* kmesg as a file: up to n bytes from off, where 0 is the oldest byte still kept; into the kernel's memory */
long
kmesgread(char *buf, long n, u64 off)
{
	u64 start;
	long i;
	int x;

	x = conslock();
	start = kmesg->w > Kmesgsize ? kmesg->w - Kmesgsize : 0;
	for(i = 0; i < n && start + off + i < kmesg->w; i++)
		buf[i] = kmesg->buf[(start + off + i) % Kmesgsize];
	consunlock(x);
	return i;
}

/* up to n bytes of the log from byte *at of all there's been, or from the oldest still kept: *at is then where they begin */
long
kmesgfrom(char *buf, long n, u64 *at)
{
	long i;
	int x;

	x = conslock();
	if(kmesg->w > Kmesgsize && *at < kmesg->w - Kmesgsize)
		*at = kmesg->w - Kmesgsize;
	for(i = 0; i < n && *at + i < kmesg->w; i++)
		buf[i] = kmesg->buf[(*at + i) % Kmesgsize];
	consunlock(x);
	return i;
}

void
lastloginit(void)
{
	Kmesg *k;
	u64 start;

	if(kmesgpa == 0)
		return;
	k = KADDR(kmesgpa);
	if(k->magic == Kmesgmagic && k->w > 0){
		nlast = k->w < Kmesgsize ? k->w : Kmesgsize;
		last = malloc(nlast);
		if(last == nil)
			nlast = 0;
		start = k->w - nlast;
		for(usize i = 0; i < nlast; i++)
			last[i] = k->buf[(start + i) % Kmesgsize];
	}
	/* the magic goes in last, once the ring under it is whole */
	k->magic = 0;
	memmove(k->buf, early.buf, Kmesgsize);
	k->w = early.w;
	k->magic = Kmesgmagic;
	kmesg = k;
	print("torch: lastlog %lu bytes from the boot before, kmesg at %#lx\n", nlast, kmesgpa);
}

char*
lastlog(usize *n)
{
	*n = nlast;
	return last;
}
