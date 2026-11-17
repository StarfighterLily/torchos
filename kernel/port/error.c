#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * Errors (docs/kernel.md, "Errors in the kernel"), Plan 9's way. Each
 * waserror() takes the next Label in up->errlab; error() sets the process's
 * error string and goes back to the newest one, where waserror() returns 1
 * and the code there undoes its part and either recovers or passes the
 * error on with nexterror(). The system call entry holds the outermost.
 *
 * As with setjmp, a local variable changed between waserror() and error()
 * and used after it must be volatile.
 */

Label*
errlab(void)
{
	if(up == nil)
		panic("waserror with no process");
	if(up->nerrlab >= Nerrlab)
		panic("waserror: %d deep in %s", up->nerrlab, up->name);
	return &up->errlab[up->nerrlab++];
}

void
nexterror(void)
{
	if(up == nil || up->nerrlab <= 0)
		panic("error with nothing to catch it: %s", up != nil ? up->errstr : "no process");
	gotolabel(&up->errlab[--up->nerrlab]);
}

void
error(char *err)
{
	if(up == nil)
		panic("error with no process: %s", err);
	kstrcpy(up->errstr, err, ERRMAX);
	nexterror();
}

void
errorf(char *fmt, ...)
{
	va_list ap;

	if(up == nil)
		panic("error with no process: %s", fmt);
	va_start(ap, fmt);
	vsnprint(up->errstr, ERRMAX, fmt, ap);
	va_end(ap);
	nexterror();
}

/* copy a string into n bytes, cut short if it must be, at a whole UTF-8 sequence */
void
kstrcpy(char *to, char *from, int n)
{
	int i;

	if(n <= 0)
		return;
	for(i = 0; i < n-1 && from[i] != 0; i++)
		to[i] = from[i];
	while(i > 0 && (from[i] & 0xc0) == 0x80)	/* cut in a sequence: back to its start */
		i--;
	to[i] = 0;
}
