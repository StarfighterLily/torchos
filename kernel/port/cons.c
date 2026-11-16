#include "u.h"
#include "lib.h"
#include "port.h"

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
 */

enum {
	Ncons	= 4,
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

void
consadd(void (*puts)(char*, int))
{
	if(ncons < Ncons)
		consout[ncons++] = puts;
}

void
consputs(char *s, int n)
{
	for(int i = 0; i < n; i++)
		kmesg->buf[kmesg->w++ % Kmesgsize] = s[i];
	for(int i = 0; i < ncons; i++)
		consout[i](s, n);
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
