/*
 * host.c: the kernel's services, as Hearth's shared code uses them, for
 * the host tools: errors by setjmp and longjmp, print, the time, and a
 * block cache over a file or a piece of memory (tools/hearth/hearthsys.h).
 */
#include "hearthsys.h"

jmp_buf	herrlab[Nerrlab];
int	hnerrlab;
vlong	hosttime;
int	hostquiet;
static char errbuf[ERRMAX];

static noreturn void
fatal(char *what)
{
	fprintf(stderr, "hearth host: %s\n", what);
	fflush(stdout);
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
		fprintf(stderr, "hearth host: error with no waserror: %s\n", errbuf);
		exit(2);
	}
	longjmp(herrlab[--hnerrlab], 1);
}

noreturn void
error(char *s)
{
	if(s != errbuf){
		strncpy(errbuf, s, ERRMAX-1);
		errbuf[ERRMAX-1] = 0;
	}
	nexterror();
}

noreturn void
errorf(char *fmt, ...)
{
	va_list a;

	va_start(a, fmt);
	vsnprintf(errbuf, ERRMAX, fmt, a);
	va_end(a);
	nexterror();
}

char*
herrstr(void)
{
	return errbuf;
}

int
print(const char *fmt, ...)
{
	va_list a;
	int n;

	if(hostquiet)
		return 0;
	va_start(a, fmt);
	n = vprintf(fmt, a);
	va_end(a);
	return n;
}

int
snprint(char *buf, usize n, const char *fmt, ...)
{
	va_list a;
	int r;

	va_start(a, fmt);
	r = vsnprintf(buf, n, fmt, a);
	va_end(a);
	return r;
}

vlong
nsec(void)
{
	return hosttime;
}

static Bdev*
newdev(uvlong nblock)
{
	Bdev *d;

	d = calloc(1, sizeof *d);
	if(d == nil)
		fatal("out of memory");
	d->nblock = nblock;
	d->nhash = 4096;
	d->hash = calloc(d->nhash, sizeof d->hash[0]);
	if(d->hash == nil)
		fatal("out of memory");
	return d;
}

Bdev*
bdevfile(char *path, uvlong base, uvlong nblock, int create)
{
	Bdev *d;
	FILE *f;
	vlong len;

	f = fopen(path, create ? "w+b" : "r+b");
	if(f == nil)
		f = fopen(path, "rb");
	if(f == nil)
		return nil;
	if(nblock == 0){
		fseeko(f, 0, SEEK_END);
		len = ftello(f);
		nblock = (uvlong)len > base ? (len - base) / Bsize : 0;
	}
	d = newdev(nblock);
	d->f = f;
	d->base = base;
	return d;
}

Bdev*
bdevmem(uchar *mem, uvlong nblock)
{
	Bdev *d;

	d = newdev(nblock);
	d->mem = mem;
	return d;
}

static int
io(Bdev *d, uvlong no, uchar *data, int write)
{
	if(d->fault != nil && d->fault(d, no, write))
		return -1;
	if(write){
		d->nwrite++;
		if(d->wlimit != 0 && d->nwrite > d->wlimit)
			return 0;	/* the machine stopped before this one */
		if(d->logwrite != nil)
			d->logwrite(d, no, data);
	}else
		d->nread++;
	if(d->mem != nil){
		if(write)
			memmove(d->mem + no*Bsize, data, Bsize);
		else
			memmove(data, d->mem + no*Bsize, Bsize);
		return 0;
	}
	if(fseeko(d->f, (off_t)(d->base + no*Bsize), SEEK_SET) != 0)
		return -1;
	if(write)
		return fwrite(data, 1, Bsize, d->f) == Bsize ? 0 : -1;
	if(fread(data, 1, Bsize, d->f) != Bsize){
		/* past the end of a file being made: zeros */
		if(!feof(d->f))
			return -1;
		clearerr(d->f);
		memset(data, 0, Bsize);
	}
	return 0;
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
		b = calloc(1, sizeof *b);
		if(b == nil || (b->data = malloc(Bsize)) == nil)
			fatal("out of memory");
		b->dev = d;
		b->no = no;
		b->hnext = d->hash[h];
		d->hash[h] = b;
		b->next = d->all;
		d->all = b;
	}
	if(b->held){
		fprintf(stderr, "hearth host: block %llu held twice\n", no);
		fatal("a Buf held twice");
	}
	b->held = 1;
	d->held++;
	return b;
}

Buf*
bread(Bdev *d, uvlong no)
{
	Buf *b;

	b = bget(d, no);
	if(b->valid)
		return b;
	b->checked = 0;
	if(io(d, no, b->data, 0) < 0){
		brelse(b);
		error(Eio);
	}
	b->valid = 1;
	return b;
}

/* the kernel's never fails: a read that does is for the bread that wants the block */
void
bahead(Bdev *d, uvlong no, int n)
{
	Buf *b;

	for(; n > 0 && no < d->nblock; n--, no++){
		for(b = d->hash[no % d->nhash]; b != nil; b = b->hnext)
			if(b->no == no)
				break;
		if(b != nil || waserror())
			continue;
		brelse(bread(d, no));
		poperror();
	}
}

void
brelse(Buf *b)
{
	if(!b->held)
		fatal("brelse of a Buf not held");
	b->held = 0;
	b->dev->held--;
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
	int r;

	r = io(b->dev, b->no, b->data, 1);
	b->valid = r == 0;
	if(r < 0)
		b->checked = 0;
	b->flags &= ~(Bdirty|Bpinned);
	brelse(b);
	if(r < 0)
		error(Eio);
}

/*
 * The dirty blocks, in the order they were first cached unless shuffled:
 * the cache's writes promise none.
 */
void
bsync(Bdev *d)
{
	Buf *b, **v, *t;
	u64 n, i, j;
	int bad;

	n = 0;
	for(b = d->all; b != nil; b = b->next)
		if(b->flags & Bdirty)
			n++;
	v = malloc((n ? n : 1) * sizeof *v);
	if(v == nil)
		fatal("out of memory");
	n = 0;
	for(b = d->all; b != nil; b = b->next)
		if(b->flags & Bdirty)
			v[n++] = b;
	if(d->shuffle != nil)
		for(i = n; i > 1; i--){
			j = d->shuffle(i);
			t = v[i-1];
			v[i-1] = v[j];
			v[j] = t;
		}
	bad = 0;
	for(i = 0; i < n; i++){
		b = v[i];
		if(io(d, b->no, b->data, 1) < 0){
			bad = 1;
			b->valid = 0;
			b->checked = 0;
		}
		b->flags &= ~Bdirty;
	}
	free(v);
	if(d->f != nil)
		fflush(d->f);
	if(bad)
		error(Eio);
}

static void
drop(Bdev *d, int dirty)
{
	Buf *b, **l;
	int h;

	for(h = 0; h < d->nhash; h++)
		for(l = &d->hash[h]; (b = *l) != nil; ){
			if(b->held || ((b->flags & (Bdirty|Bpinned)) && !dirty)){
				l = &b->hnext;
				continue;
			}
			*l = b->hnext;
			b->no = ~0ULL;		/* off the hash; freed below */
		}
	for(l = &d->all; (b = *l) != nil; ){
		if(b->no == ~0ULL){
			*l = b->next;
			free(b->data);
			free(b);
		}else
			l = &b->next;
	}
}

void
bforget(Bdev *d)
{
	drop(d, 0);
}

void
bcrash(Bdev *d)
{
	drop(d, 1);
}

void
bdevclose(Bdev *d)
{
	if(d->held != 0)
		fatal("bdevclose with blocks held");
	if(waserror())
		fprintf(stderr, "hearth host: bdevclose: %s\n", errbuf);
	else{
		bsync(d);
		poperror();
	}
	bcrash(d);
	if(d->f != nil)
		fclose(d->f);
	free(d->hash);
	free(d);
}
