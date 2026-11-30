#include "u.h"
#include "lib.h"
#include "port.h"
#include "net.h"

/*
 * Blocks: packets (net.h). Each is one allocation, the Block and then its
 * memory, so that a whole Ethernet frame with its headroom is in the
 * heap's 2 KB class.
 */

Block*
blockalloc(usize n)
{
	Block *b;

	if(n < Ethermin)
		n = Ethermin;		/* so that etheroq seldom has to copy it to pad it */
	b = malloc(sizeof *b + Bhdr + n);
	if(b == nil)
		return nil;
	b->base = (uchar*)(b+1);
	b->rp = b->wp = b->base + Bhdr;
	b->lim = b->rp + n;
	return b;
}

void
blockfree(Block *b)
{
	free(b);
}

Block*
blockcopy(Block *b)
{
	Block *nb;

	nb = blockalloc(BLEN(b));
	if(nb == nil)
		return nil;
	memmove(nb->wp, b->rp, BLEN(b));
	nb->wp += BLEN(b);
	return nb;
}

/* what the heap gave for it: a power of two */
usize
blocksize(Block *b)
{
	usize n, k;

	n = b->lim - (uchar*)b;
	for(k = 256; k < n || (k > 2048 && k < PGSIZE); k *= 2)
		;
	return k;
}

uchar*
blockpush(Block *b, usize n)
{
	if((usize)(b->rp - b->base) < n)
		panic("blockpush: no room for %lu bytes", n);
	b->rp -= n;
	return b->rp;
}

int
bqput(Bqueue *q, Block *b)
{
	if(q->n >= q->max){
		blockfree(b);
		return -1;
	}
	b->next = nil;
	if(q->head == nil)
		q->head = b;
	else
		q->tail->next = b;
	q->tail = b;
	q->n++;
	return 0;
}

Block*
bqget(Bqueue *q)
{
	Block *b;

	b = q->head;
	if(b == nil)
		return nil;
	q->head = b->next;
	b->next = nil;
	q->n--;
	return b;
}

void
bqflush(Bqueue *q)
{
	Block *b;

	while((b = bqget(q)) != nil)
		blockfree(b);
}
