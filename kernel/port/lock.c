#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * Locks (docs/kernel.md, "Locks"): the spin lock, which is the kind an
 * interrupt handler may take, and the big lock. ilock turns interrupts off
 * on this CPU and then spins, so the holder is never interrupted by
 * something that wants it too. QLock and Rendez are in rendez.c.
 *
 * A process is never taken off its CPU in the kernel except where it asks,
 * so between two waits m stays the same CPU.
 */

/*
 * A lock held this long is never coming back: say so rather than hang.
 * Both the cycles and the loops, since a virtual machine may be stopped a
 * while and its counter not.
 */
#define Stuck	(cyclefreq * 30)
enum {
	Stuckloops = 1<<24,
};

/* before archinit there's one CPU and no m */
#define COUNT(n)	do{ if(machs[0] != nil) m->nilock += (n); }while(0)

static noreturn void
stuck(void *pc, char *what)
{
	uintptr off;
	const char *name;

	name = symlookup((uintptr)pc, &off);
	panic("%s: stuck, wanted by %s", what, name != nil ? name : "?");
}

void
ilock(Lock *l)
{
	u64 start, n;
	int s;

	s = splhi();
	start = n = 0;
	while(__atomic_exchange_n(&l->key, 1, __ATOMIC_ACQUIRE)){
		while(__atomic_load_n(&l->key, __ATOMIC_RELAXED)){
			archpause();
			if((++n & 0xffff) != 0 || cyclefreq == 0)
				continue;
			if(start == 0)
				start = cycles();
			else if(n > Stuckloops && cycles() - start > Stuck)
				stuck(__builtin_return_address(0), "ilock");
		}
	}
	l->spl = s;
	COUNT(1);
}

int
canilock(Lock *l)
{
	int s;

	s = splhi();
	if(__atomic_exchange_n(&l->key, 1, __ATOMIC_ACQUIRE)){
		splx(s);
		return 0;
	}
	l->spl = s;
	COUNT(1);
	return 1;
}

void
iunlock(Lock *l)
{
	int s;

	s = l->spl;
	COUNT(-1);
	__atomic_store_n(&l->key, 0, __ATOMIC_RELEASE);
	splx(s);
}

/*
 * The big lock: one process in the kernel at a time (D8). Whoever holds it
 * isn't interrupted into wanting it, so it needn't turn interrupts off;
 * but it may be wanted with them off (by the scheduler), and its holder
 * may then be waiting for this CPU to flush its TLB: hence tlbpoll.
 *
 * A CPU whose process makes one call after another would take it again
 * before another CPU saw it free. So letting it go with others waiting,
 * it stands aside a moment for one of them to have it.
 */
static struct {
	u32	key;
	u32	waiting;	/* CPUs spinning for it */
	u32	turns;		/* times it has been taken */
} big;

enum {
	Aside	= 200,		/* archpause()s */
};

void
bigacquire(void)
{
	u64 start, since, t, n;
	u32 turns;

	if(__atomic_exchange_n(&big.key, 1, __ATOMIC_ACQUIRE)){
		start = since = cycles();
		n = 0;
		turns = big.turns;
		__atomic_add_fetch(&big.waiting, 1, __ATOMIC_SEQ_CST);
		do{
			while(__atomic_load_n(&big.key, __ATOMIC_RELAXED)){
				tlbpoll();
				archpause();
				if((++n & 0xffff) != 0)
					continue;
				if(big.turns != turns){
					/* not stuck: others are having it */
					turns = big.turns;
					since = cycles();
					n = 0;
				}else if(n > Stuckloops && cycles() - since > Stuck)
					stuck(__builtin_return_address(0), "biglock");
			}
		}while(__atomic_exchange_n(&big.key, 1, __ATOMIC_ACQUIRE));
		__atomic_sub_fetch(&big.waiting, 1, __ATOMIC_SEQ_CST);
		t = cycles() - start;
		m->bigwaits++;
		m->bigspin += t;
	}
	big.turns++;
}

void
bigrelease(void)
{
	u32 turns;

	turns = big.turns;
	__atomic_store_n(&big.key, 0, __ATOMIC_SEQ_CST);
	if(__atomic_load_n(&big.waiting, __ATOMIC_SEQ_CST) == 0)
		return;
	for(int i = 0; i < Aside && __atomic_load_n(&big.turns, __ATOMIC_RELAXED) == turns; i++)
		archpause();
}

void
biglock(void)
{
	if(up->big)
		panic("biglock: %s has it", up->name);
	bigacquire();
	up->big = 1;
}

/*
 * For work in the kernel that goes on as long as a program asks: let the
 * others in, if any are waiting. The caller holds nothing the big lock
 * guards.
 */
void
bigbreathe(void)
{
	if(!up->big || __atomic_load_n(&big.waiting, __ATOMIC_RELAXED) == 0)
		return;
	bigunlock();
	biglock();
}

void
bigunlock(void)
{
	if(!up->big)
		panic("bigunlock: %s hasn't it", up->name);
	up->big = 0;
	bigrelease();
}
