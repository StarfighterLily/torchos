/*
 * sys.c: the kernel's services as Hearth's shared code uses them, for
 * Torch's mkhearth and hearthck (hearthsys.h): errors by setjmp and
 * longjmp, and a block cache over a file descriptor, kept to Bcachemax
 * blocks.
 */
#include "hearthsys.h"

enum {
	Bcachemax	= 2048,		/* 8 MB of blocks */
	Nhash		= 1024,
	Runmax		= 64,		/* blocks in one write: 256 KB */
};

int	hnerrlab;
static jmp_buf	herrlab[Nerrlab];
static char	errbuf[ERRMAX];

static noreturn void
fatal(char *what)
{
	fprint(2, "hearth: %s\n", what);
	abort();
}

jmp_buf*
errlab(void)
{
	if(hnerrlab >= Nerrlab)
		fatal("waserror nested too deep");
	return &herrlab[hnerrlab++];
}

noreturn void
nexterror(void)
{
	if(hnerrlab <= 0){
		fprint(2, "hearth: error with no waserror: %s\n", errbuf);
		exits(errbuf);
	}
	longjmp(herrlab[--hnerrlab], 1);
}

noreturn void
error(char *s)
{
	if(s != errbuf)
		strecpy(errbuf, errbuf+sizeof errbuf, s);
	nexterror();
}

noreturn void
errorf(char *fmt, ...)
{
	va_list a;

	va_start(a, fmt);
	vsnprint(errbuf, sizeof errbuf, fmt, a);
	va_end(a);
	nexterror();
}

char*
herrstr(void)
{
	return errbuf;
}

Bdev*
bdevopen(int fd, uvlong base, uvlong nblock)
{
	Bdev *d;

	d = mallocz(sizeof *d, 1);
	if(d == nil)
		return nil;
	d->fd = fd;
	d->base = base;
	d->nblock = nblock;
	d->nhash = Nhash;
	d->hash = mallocz(d->nhash * sizeof d->hash[0], 1);
	if(d->hash == nil){
		free(d);
		return nil;
	}
	return d;
}

/*
 * n blocks from no, in one transfer: 0, or -1 with errbuf saying why.
 * A read short of the end of a file being made is zeros.
 */
static int
io(Bdev *d, uvlong no, uchar *data, long n, int write)
{
	long r;

	if(write){
		d->nwrite += n;
		d->unflushed = 1;
		r = pwrite(d->fd, data, n*Bsize, d->base + no*Bsize);
	}else{
		d->nread += n;
		r = pread(d->fd, data, n*Bsize, d->base + no*Bsize);
		if(r >= 0 && r < n*Bsize){
			memset(data+r, 0, n*Bsize - r);
			r = n*Bsize;
		}
	}
	if(r == n*Bsize)
		return 0;
	if(r < 0)
		snprint(errbuf, sizeof errbuf, "%s: %r", Eio);
	else
		strecpy(errbuf, errbuf+sizeof errbuf, Eio);
	return -1;
}

static int
byno(const void *a, const void *b)
{
	Buf *x, *y;

	x = *(Buf**)a;
	y = *(Buf**)b;
	return x->no < y->no ? -1 : x->no > y->no;
}

/*
 * The dirty blocks (but those held, if skipheld), in block order, a run
 * of contiguous ones in one write: the cache's writes promise no order,
 * so any is allowed. A failed run's blocks are forgotten, as the host's
 * are, and the last failure is the error.
 */
static void
writedirty(Bdev *d, int skipheld)
{
	Buf *b, **v;
	uchar *run;
	usize n, i, j, k;
	int bad;

	n = 0;
	for(b = d->all; b != nil; b = b->next)
		if((b->flags & Bdirty) && !(skipheld && b->held))
			n++;
	if(n == 0)
		return;
	v = malloc(n * sizeof *v);
	run = malloc(Runmax*Bsize);
	if(v == nil || run == nil){
		free(v);
		free(run);
		error(Enomem);
	}
	n = 0;
	for(b = d->all; b != nil; b = b->next)
		if((b->flags & Bdirty) && !(skipheld && b->held))
			v[n++] = b;
	qsort(v, n, sizeof v[0], byno);
	bad = 0;
	for(i = 0; i < n; i = j){
		for(j = i+1; j < n && j-i < Runmax && v[j]->no == v[j-1]->no+1; j++)
			;
		for(k = i; k < j; k++)
			memmove(run + (k-i)*Bsize, v[k]->data, Bsize);
		if(io(d, v[i]->no, run, j-i, 1) < 0){
			bad = 1;
			for(k = i; k < j; k++){
				v[k]->valid = 0;
				v[k]->checked = 0;
			}
		}
		for(k = i; k < j; k++)
			v[k]->flags &= ~Bdirty;
	}
	free(v);
	free(run);
	if(bad)
		error(errbuf);
}

void
bsync(Bdev *d)
{
	writedirty(d, 0);
	if(!d->unflushed)
		return;
	if(fsync(d->fd) < 0){
		snprint(errbuf, sizeof errbuf, "%s: %r", Eio);
		error(errbuf);
	}
	d->unflushed = 0;
}

/*
 * Over Bcachemax, the dirty blocks not held written (a held one may be
 * half changed, and about to be pinned) and every one not held, dirty
 * or pinned forgotten.
 */
static void
trim(Bdev *d)
{
	Buf *b, **l, **h;

	if(d->ncached < Bcachemax)
		return;
	writedirty(d, 1);
	for(l = &d->all; (b = *l) != nil; ){
		if(b->held || (b->flags & (Bdirty|Bpinned))){
			l = &b->next;
			continue;
		}
		*l = b->next;
		for(h = &d->hash[b->no % d->nhash]; *h != b; h = &(*h)->hnext)
			;
		*h = b->hnext;
		free(b->data);
		free(b);
		d->ncached--;
	}
}

Buf*
bget(Bdev *d, uvlong no)
{
	Buf *b;
	int h;

	if(no >= d->nblock)
		error(Eblock);
	h = no % d->nhash;
	for(b = d->hash[h]; b != nil; b = b->hnext)
		if(b->no == no)
			break;
	if(b == nil){
		trim(d);
		b = mallocz(sizeof *b, 1);
		if(b == nil || (b->data = malloc(Bsize)) == nil){
			free(b);
			error(Enomem);
		}
		b->dev = d;
		b->no = no;
		b->hnext = d->hash[h];
		d->hash[h] = b;
		b->next = d->all;
		d->all = b;
		d->ncached++;
	}
	if(b->held)
		fatal("a block held twice");
	b->held = 1;
	return b;
}

static int
cached(Bdev *d, uvlong no)
{
	Buf *b;

	for(b = d->hash[no % d->nhash]; b != nil; b = b->hnext)
		if(b->no == no)
			return 1;
	return 0;
}

Buf*
bread(Bdev *d, uvlong no)
{
	Buf *b;

	b = bget(d, no);
	if(b->valid)
		return b;
	b->checked = 0;
	if(io(d, no, b->data, 1, 0) < 0){
		brelse(b);
		error(errbuf);
	}
	b->valid = 1;
	return b;
}

/* the first of them not cached, and those after it to the first that is */
void
bahead(Bdev *d, uvlong no, int n)
{
	Buf *b;
	uchar *run;
	int i, k;

	if(n > Runmax)
		n = Runmax;
	if(no >= d->nblock || (uvlong)n > d->nblock - no)
		return;
	for(; n > 0 && cached(d, no); n--, no++)
		;
	for(k = 0; k < n && !cached(d, no+k); k++)
		;
	if(d->ncached + k >= Bcachemax)
		return;		/* trim might write, and if that failed nobody would hear */
	if(k < 2 || (run = malloc(k*Bsize)) == nil)
		return;
	if(io(d, no, run, k, 0) < 0){
		free(run);
		return;
	}
	if(waserror()){
		free(run);
		return;
	}
	for(i = 0; i < k; i++){
		b = bget(d, no+i);
		if(!b->valid){
			memmove(b->data, run + i*Bsize, Bsize);
			b->checked = 0;
			b->valid = 1;
		}
		brelse(b);
	}
	poperror();
	free(run);
}

void
brelse(Buf *b)
{
	if(!b->held)
		fatal("brelse of a block not held");
	b->held = 0;
}

void
bdwrite(Buf *b)
{
	b->valid = 1;
	b->flags = (b->flags & ~Bpinned) | Bdirty;
	brelse(b);
}

void
bpin(Buf *b)
{
	b->valid = 1;
	b->flags = (b->flags & ~Bdirty) | Bpinned;
	brelse(b);
}

void
bdiscard(Buf *b)
{
	b->valid = 0;
	b->checked = 0;
	b->flags = 0;
	brelse(b);
}

void
bwrite(Buf *b)
{
	b->flags &= ~(Bdirty|Bpinned);
	if(io(b->dev, b->no, b->data, 1, 1) < 0){
		b->valid = 0;
		b->checked = 0;
		brelse(b);
		error(errbuf);
	}
	b->valid = 1;
	brelse(b);
}

void
bdevclose(Bdev *d)
{
	Buf *b;

	for(b = d->all; b != nil; b = b->next)
		if(b->held)
			fatal("bdevclose with blocks held");
	bsync(d);
	while((b = d->all) != nil){
		d->all = b->next;
		free(b->data);
		free(b);
	}
	free(d->hash);
	free(d);
}
