#include <u.h>
#include <libc.h>

/*
 * lock.c: Lock, for processes sharing memory (rfork's RFMEM), Plan 9's
 * newer kind. key counts the holder and those waiting; one that finds it
 * taken waits on the semaphore sem, which unlock gives one to when anyone
 * is waiting. Uncontended, neither costs a system call. ainc, adec and cas
 * are each machine's atom.S.
 */

void
lock(Lock *l)
{
	if(ainc(&l->key) == 1)
		return;		/* 0 to 1: ours */
	while(semacquire(&l->sem, 1) < 0)
		;		/* a note interrupted the wait: wait again */
}

void
unlock(Lock *l)
{
	if(adec(&l->key) == 0)
		return;		/* 1 to 0: nobody waiting */
	semrelease(&l->sem, 1);
}

/* only if nobody holds it: never counted as waiting, so nothing to undo */
int
canlock(Lock *l)
{
	return cas(&l->key, 0, 1);
}
