#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * Locks (docs/kernel.md, "Locks"). So far only the kind an interrupt
 * handler may take: ilock turns interrupts off on this CPU and then spins
 * for the lock, so the holder is never interrupted by something that wants
 * it too. With one CPU the spin never happens; it's there for N6.
 * QLock, RWlock and Rendez come with processes (N3).
 */

void
ilock(Lock *l)
{
	int s;

	s = splhi();
	while(__atomic_exchange_n(&l->key, 1, __ATOMIC_ACQUIRE))
		;
	l->spl = s;
}

void
iunlock(Lock *l)
{
	int s;

	s = l->spl;
	__atomic_store_n(&l->key, 0, __ATOMIC_RELEASE);
	splx(s);
}

/*
 * Wait for something an interrupt handler will do. The test is made with
 * interrupts off and archidle turns them on as it halts, so a handler
 * can't make cond true between the test and the halt and be missed.
 * From N3 this is sleep() on a Rendez, and other processes run meanwhile.
 */
void
waitfor(int (*cond)(void*), void *arg)
{
	int s;

	s = splhi();
	while(!cond(arg)){
		archidle();
		splhi();
	}
	splx(s);
}
