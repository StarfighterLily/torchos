#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * Buffered I/O, Plan 9's libbio in shape (docs/userland.md). Reading,
 * the data is b[lo..e) with p the next byte; a refill keeps the last
 * Bungetsize bytes taken below the new data so Bungetc and Bungetrune
 * always work once. Writing, b[Bungetsize..p) waits for Bflush.
 */

#define BBUF(bp)	((bp)->b + Bungetsize)

int
Binit(Biobuf *bp, int fd, int mode)
{
	mode &= 3;
	if(mode != OREAD && mode != OWRITE){
		werrstr("Binit: mode must be OREAD or OWRITE");
		return -1;
	}
	bp->fd = fd;
	bp->mode = mode;
	bp->flag = 0;
	bp->eof = 0;
	bp->runesize = 0;
	bp->rdline = 0;
	bp->lo = bp->p = BBUF(bp);
	bp->e = mode == OREAD ? BBUF(bp) : bp->b + sizeof bp->b;
	bp->off = 0;
	return 0;
}

Biobuf*
Bfdopen(int fd, int mode)
{
	Biobuf *bp;

	if((bp = malloc(sizeof *bp)) == nil)
		return nil;
	if(Binit(bp, fd, mode) < 0){
		free(bp);
		return nil;
	}
	bp->flag = 1;
	return bp;
}

Biobuf*
Bopen(char *name, int mode)
{
	Biobuf *bp;
	int fd;

	if((mode & 3) == OWRITE)
		fd = create(name, mode, 0664);
	else
		fd = open(name, mode);
	if(fd < 0)
		return nil;
	if((bp = Bfdopen(fd, mode)) == nil){
		close(fd);
		return nil;
	}
	return bp;
}

int
Bterm(Biobuf *bp)
{
	int r;

	r = 0;
	if(bp->mode == OWRITE)
		r = Bflush(bp);
	if(bp->flag){
		close(bp->fd);
		free(bp);
	}
	return r;
}

int
Bfildes(Biobuf *bp)
{
	return bp->fd;
}

int
Bflush(Biobuf *bp)
{
	long n, w;

	if(bp->mode != OWRITE)
		return 0;
	n = bp->p - BBUF(bp);
	if(n == 0)
		return 0;
	w = write(bp->fd, BBUF(bp), n);
	bp->p = BBUF(bp);
	if(w != n)
		return Beof;
	bp->off += n;
	return 0;
}

/* read more after what's there, keeping what may be pushed back; 0 at the end of the file, <0 on error */
static long
fill(Biobuf *bp)
{
	long keep, n;

	if(bp->eof)
		return 0;
	if(bp->p == bp->e){
		/* everything is taken: keep the last few bytes for Bungetc */
		keep = bp->e - bp->lo;
		if(keep > Bungetsize)
			keep = Bungetsize;
		memmove(BBUF(bp) - keep, bp->e - keep, keep);
		bp->lo = BBUF(bp) - keep;
		bp->p = bp->e = BBUF(bp);
	}else if(bp->e == bp->b + sizeof bp->b){
		/* full: move what's left to the start */
		n = bp->e - bp->p;
		memmove(BBUF(bp), bp->p, n);
		bp->lo = bp->p = BBUF(bp);
		bp->e = BBUF(bp) + n;
	}
	n = read(bp->fd, bp->e, bp->b + sizeof bp->b - bp->e);
	if(n <= 0){
		bp->eof = n < 0 ? -1 : 1;
		return n;
	}
	bp->e += n;
	bp->off += n;
	return n;
}

int
Bgetc(Biobuf *bp)
{
	if(bp->mode != OREAD)
		return Bbad;
	if(bp->p == bp->e && fill(bp) <= 0)
		return Beof;
	return *bp->p++;
}

int
Bungetc(Biobuf *bp)
{
	if(bp->mode != OREAD || bp->p <= bp->lo)
		return Bbad;
	bp->p--;
	return 1;
}

long
Bgetrune(Biobuf *bp)
{
	Rune r;
	int c;

	if((c = Bgetc(bp)) < 0)
		return c;
	if(c < Runeself){
		bp->runesize = 1;
		return c;
	}
	bp->p--;
	while(!fullrune((char*)bp->p, bp->e - bp->p) && fill(bp) > 0)
		;
	if(!fullrune((char*)bp->p, bp->e - bp->p)){
		bp->p++;
		bp->runesize = 1;
		return Runeerror;
	}
	bp->runesize = chartorune(&r, (char*)bp->p);
	bp->p += bp->runesize;
	return r;
}

int
Bungetrune(Biobuf *bp)
{
	if(bp->mode != OREAD || bp->p - bp->runesize < bp->lo)
		return Bbad;
	bp->p -= bp->runesize;
	bp->runesize = 0;
	return 1;
}

long
Bread(Biobuf *bp, void *buf, long n)
{
	uchar *d;
	long k, got;

	if(bp->mode != OREAD)
		return Bbad;
	d = buf;
	got = 0;
	while(got < n){
		if(bp->p == bp->e && fill(bp) <= 0)
			break;
		k = bp->e - bp->p;
		if(k > n - got)
			k = n - got;
		memmove(d + got, bp->p, k);
		bp->p += k;
		got += k;
	}
	return got;
}

int
Bputc(Biobuf *bp, int c)
{
	if(bp->mode != OWRITE)
		return Bbad;
	if(bp->p == bp->e && Bflush(bp) < 0)
		return Beof;
	*bp->p++ = c;
	return 0;
}

int
Bputrune(Biobuf *bp, long c)
{
	char buf[UTFmax];
	Rune r;
	int n;

	r = c;
	n = runetochar(buf, &r);
	return Bwrite(bp, buf, n) == n ? n : Beof;
}

long
Bwrite(Biobuf *bp, void *buf, long n)
{
	uchar *s;
	long k, done;

	if(bp->mode != OWRITE)
		return Bbad;
	s = buf;
	for(done = 0; done < n; done += k){
		if(bp->p == bp->e && Bflush(bp) < 0)
			return Beof;
		k = bp->e - bp->p;
		if(k > n - done)
			k = n - done;
		memmove(bp->p, s + done, k);
		bp->p += k;
	}
	return n;
}

/*
 * The next line, in the buffer, ending with delim (which stays in it).
 * nil at the end of the file or for a line longer than the buffer, which
 * is skipped; Blinelen says how long it was. A last line with no delim
 * is left for Bread or Brdstr.
 */
char*
Brdline(Biobuf *bp, int delim)
{
	uchar *q, *s;
	long scanned;

	if(bp->mode != OREAD)
		return nil;
	scanned = 0;
	for(;;){
		q = memchr(bp->p + scanned, delim, bp->e - bp->p - scanned);
		if(q != nil){
			s = bp->p;
			bp->rdline = q + 1 - s;
			bp->p = q + 1;
			return (char*)s;
		}
		scanned = bp->e - bp->p;
		if(scanned == Bsize){
			bp->rdline = scanned;
			bp->p = bp->e;
			return nil;
		}
		if(fill(bp) <= 0){
			bp->rdline = bp->e - bp->p;
			return nil;
		}
	}
}

int
Blinelen(Biobuf *bp)
{
	return bp->rdline;
}

/* the next line, of any length, malloc'd; the delim replaced by 0 if nulldelim; nil at the end */
char*
Brdstr(Biobuf *bp, int delim, int nulldelim)
{
	char *s, *ns;
	uchar *q;
	long n, k;

	if(bp->mode != OREAD)
		return nil;
	s = nil;
	n = 0;
	for(;;){
		if(bp->p == bp->e && fill(bp) <= 0)
			break;
		q = memchr(bp->p, delim, bp->e - bp->p);
		k = q != nil ? q + 1 - bp->p : bp->e - bp->p;
		if((ns = realloc(s, n + k + 1)) == nil){
			free(s);
			return nil;
		}
		s = ns;
		memmove(s + n, bp->p, k);
		n += k;
		bp->p += k;
		if(q != nil)
			break;
	}
	if(s == nil)
		return nil;
	if(nulldelim && n > 0 && s[n-1] == delim)
		n--;
	s[n] = 0;
	bp->rdline = n;
	return s;
}

vlong
Boffset(Biobuf *bp)
{
	if(bp->mode == OWRITE)
		return bp->off + (bp->p - BBUF(bp));
	return bp->off - (bp->e - bp->p);
}

int
Bvprint(Biobuf *bp, const char *fmt, va_list ap)
{
	char *s;
	long n;

	if((s = vsmprint(fmt, ap)) == nil)
		return -1;
	n = strlen(s);
	n = Bwrite(bp, s, n);
	free(s);
	return n;
}

int
Bprint(Biobuf *bp, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = Bvprint(bp, fmt, ap);
	va_end(ap);
	return n;
}
