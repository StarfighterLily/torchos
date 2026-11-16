#include "u.h"
#include "lib.h"
#include "port.h"

/*
 * The kernel's console: everything printed goes to kmesg and to each
 * output a driver has added (the serial line, the framebuffer).
 * kmesg is a ring of the last Kmesgsize bytes; #c/kmesg will read it.
 */

enum {
	Ncons = 4,
};

static void (*consout[Ncons])(char*, int);
static int ncons;

char kmesg[Kmesgsize];
uint kmesgw;		/* bytes ever written; the newest is kmesg[(kmesgw-1) % Kmesgsize] */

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
		kmesg[kmesgw++ % Kmesgsize] = s[i];
	for(int i = 0; i < ncons; i++)
		consout[i](s, n);
}
