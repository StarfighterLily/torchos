#include <u.h>
#include <libc.h>
#include "ash.h"

/*
 * stream.c: a file's contents, or a directory's entries, as blocks
 * (docs/storage.md, "Byte by byte"). Cut into 64 KB blocks; past one,
 * pointer blocks of up to 2,048 hashes over them, as many levels as the
 * length needs. The tree's shape follows from the length alone, so a
 * reader finds the block holding any offset by dividing.
 *
 * The writer stores each block as it fills: lev[k] holds the hashes of
 * the level below (leaves in lev[1]) not yet put in a pointer block, and
 * a full one is put in one at once, which is the same block the whole
 * tree would have there. At the end, those partly full are put in
 * pointer blocks up to the stream's depth, and the top's hash is the
 * only one left, in lev[depth+1].
 */

static uchar blk[Blocksize];

/* the levels of pointer blocks a stream of this length has */
int
depth(uvlong length)
{
	uvlong cap;
	int d;

	cap = Blocksize;
	for(d = 0; length > cap && d < Maxdepth; d++)
		cap *= Fanout;
	return d;
}

Swriter*
swopen(Arena *a, int type)
{
	Swriter *w;

	if((w = mallocz(sizeof *w, 1)) == nil)
		return nil;
	if((w->buf = malloc(Blocksize)) == nil){
		free(w);
		return nil;
	}
	w->a = a;
	w->type = type;
	return w;
}

void
swfree(Swriter *w)
{
	int i;

	for(i = 0; i < Maxdepth+2; i++)
		free(w->lev[i]);
	free(w->buf);
	free(w);
}

/* a hash into level k: a pointer block made of the level when it's full */
static int
push(Swriter *w, int k, uchar *hash)
{
	uchar h[Hashsize];

	if(k > Maxdepth+1){
		werrstr("stream too long");
		return -1;
	}
	if(w->lev[k] == nil && (w->lev[k] = malloc(Blocksize)) == nil)
		return -1;
	memmove(w->lev[k] + w->nlev[k]*Hashsize, hash, Hashsize);
	if(++w->nlev[k] < Fanout)
		return 0;
	if(arenawrite(w->a, Tpointer, w->lev[k], Blocksize, h) < 0)
		return -1;
	w->nlev[k] = 0;
	return push(w, k+1, h);
}

static int
leaf(Swriter *w)
{
	uchar h[Hashsize];

	if(arenawrite(w->a, w->type, w->buf, w->n, h) < 0)
		return -1;
	w->n = 0;
	w->nleaf++;
	return push(w, 1, h);
}

int
swrite(Swriter *w, uchar *p, long n)
{
	long k;

	while(n > 0){
		k = Blocksize - w->n;
		if(k > n)
			k = n;
		memmove(w->buf + w->n, p, k);
		w->n += k;
		w->length += k;
		p += k;
		n -= k;
		if(w->n == Blocksize && leaf(w) < 0)
			return -1;
	}
	return 0;
}

int
swclose(Swriter *w, uchar *hash)
{
	uchar h[Hashsize];
	int d, k;

	if((w->n > 0 || w->nleaf == 0) && leaf(w) < 0)
		goto bad;
	d = depth(w->length);
	for(k = 1; k <= d; k++)
		if(w->nlev[k] > 0){
			if(arenawrite(w->a, Tpointer, w->lev[k], w->nlev[k]*Hashsize, h) < 0)
				goto bad;
			w->nlev[k] = 0;
			if(push(w, k+1, h) < 0)
				goto bad;
		}
	if(w->nlev[d+1] != 1){
		werrstr("stream's tree is wrong");	/* never */
		goto bad;
	}
	memmove(hash, w->lev[d+1], Hashsize);
	swfree(w);
	return 0;
bad:
	swfree(w);
	return -1;
}

/* n bytes from off of the stream with this hash and length */
long
sread(Arena *a, int type, uchar *hash, uvlong length, uchar *buf, long n, uvlong off)
{
	uchar h[Hashsize];
	uvlong li, span;
	long done, k, lo;
	int d, l, np, idx, i;

	if(off >= length)
		return 0;
	if((uvlong)n > length - off)
		n = length - off;
	d = depth(length);
	for(done = 0; done < n; done += k){
		li = (off + done) / Blocksize;
		lo = (off + done) % Blocksize;
		memmove(h, hash, Hashsize);
		for(l = d; l >= 1; l--){
			span = 1;
			for(i = 1; i < l; i++)
				span *= Fanout;
			idx = (li / span) % Fanout;
			if((np = arenaread(a, h, Tpointer, blk, Blocksize)) < 0)
				return -1;
			if((idx+1) * Hashsize > np){
				werrstr("pointer block %s too short", hashfmt(h));
				return -1;
			}
			memmove(h, blk + idx*Hashsize, Hashsize);
		}
		if((np = arenaread(a, h, type, blk, Blocksize)) < 0)
			return -1;
		if(lo >= np){
			werrstr("block %s too short", hashfmt(h));
			return -1;
		}
		k = np - lo;
		if(k > n - done)
			k = n - done;
		memmove(buf + done, blk + lo, k);
	}
	return n;
}

uchar*
sreadall(Arena *a, int type, uchar *hash, uvlong length)
{
	uchar *p;

	if(length > Maxdir){
		werrstr("directory too big");
		return nil;
	}
	if((p = malloc(length + 1)) == nil)
		return nil;
	if(sread(a, type, hash, length, p, length, 0) != (long)length){
		free(p);
		return nil;
	}
	return p;
}
