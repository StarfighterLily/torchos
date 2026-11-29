#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * diff [-beruw] file1 file2: the lines to change to make file1 file2, as
 * ed's commands would (or -e, as a script for ed; or -u, with the lines
 * around them). Lines are numbered by what they say, those that are in
 * one file only set aside, and the rest compared by Myers's method ("An
 * O(ND) Difference Algorithm and Its Variations", 1986) in linear space;
 * where the files differ too much for that to be quick, the point
 * reached furthest is taken to be on the way.
 */

enum {
	Maxcost	= 4096,		/* differences followed from each end before settling for the furthest reached */
	Context	= 3,
	Unreached = -(1<<30),
};

typedef struct Line Line;
struct Line {
	uchar	*s;
	long	len;		/* with its newline */
	int	class;		/* the same for lines that count as the same */
	int	changed;
};

typedef struct File File;
struct File {
	char	*name;
	uchar	*text;
	long	len;
	Line	*line;
	long	nline;
	int	*class;		/* the lines both files have: each one's class, and which it is */
	long	*which;
	long	nclass;
};

typedef struct Hunk Hunk;
struct Hunk {
	long	a0, a1;		/* file1's lines a0 up to a1 are file2's b0 up to b1 */
	long	b0, b1;
};

typedef struct Class Class;
struct Class {
	Class	*next;
	Line	*line;
	u32	hash;
	int	n;
	int	in[2];		/* lines of it in each file */
};

static Biobuf out;
static int bflag, eflag, rflag, uflag, wflag;
static int differ, trouble;

static File f[2];
static Class **hash;
static u32 nhash;
static Class *classes;
static int nclasses;
static int *vf, *vb;		/* by diagonal: how far into file1, from the start and from the end */

static void	diff(char*, char*, int);

static void*
emalloc(usize n)
{
	void *p;

	if((p = malloc(n != 0 ? n : 1)) == nil){
		Bflush(&out);
		fprint(2, "diff: out of memory\n");
		exits("error");
	}
	return p;
}

static void
fail(char *name)
{
	char err[ERRMAX];

	errstr(err, sizeof err);
	Bflush(&out);
	fprint(2, "diff: %s: %s\n", name, err);
	trouble = 1;
}

/* a file, whole; its len -1 if it can't be read */
static void
load(File *f, char *name)
{
	uchar *p;
	long have, size, n;
	int fd;

	f->name = name;
	f->text = nil;
	f->len = -1;
	fd = 0;
	if(strcmp(name, "-") != 0 && (fd = open(name, OREAD)) < 0){
		fail(name);
		return;
	}
	size = have = 0;
	do{
		if(have == size){
			size = size != 0 ? 2*size : 64*1024;
			p = emalloc(size);
			memmove(p, f->text, have);
			free(f->text);
			f->text = p;
		}
		n = read(fd, f->text + have, size - have);
		if(n > 0)
			have += n;
	}while(n > 0);
	if(n < 0)
		fail(name);
	else
		f->len = have;
	if(fd != 0)
		close(fd);
}

static void
lines(File *f)
{
	uchar *p, *e, *q;
	long n;

	e = f->text + f->len;
	n = 0;
	for(p = f->text; p < e; p = q){
		q = memchr(p, '\n', e - p);
		q = q != nil ? q+1 : e;
		n++;
	}
	f->nline = n;
	f->line = emalloc(n*sizeof f->line[0]);
	n = 0;
	for(p = f->text; p < e; p = q){
		q = memchr(p, '\n', e - p);
		q = q != nil ? q+1 : e;
		f->line[n].s = p;
		f->line[n].len = q - p;
		f->line[n++].changed = 0;
	}
}

static int
blank(int c)
{
	return c == ' ' || c == '\t' || c == '\r';
}

/* a line's next byte as -b and -w see it, from p; -1 at the end */
static int
nextbyte(Line *l, long *p)
{
	int c;

	if(*p >= l->len)
		return -1;
	c = l->s[(*p)++];
	if((!bflag && !wflag) || !blank(c))
		return c;
	while(*p < l->len && blank(l->s[*p]))
		(*p)++;
	if(*p < l->len && (wflag || l->s[*p] == '\n'))
		return l->s[(*p)++];
	return *p < l->len ? ' ' : -1;
}

static int
same(Line *a, Line *b)
{
	long i, j;
	int c;

	if(!bflag && !wflag)
		return a->len == b->len && memcmp(a->s, b->s, a->len) == 0;
	i = j = 0;
	do{
		c = nextbyte(a, &i);
		if(c != nextbyte(b, &j))
			return 0;
	}while(c >= 0);
	return 1;
}

static void
classify(Line *l, int which)
{
	Class *c;
	u32 h;
	long i;
	int b;

	h = 2166136261U;
	for(i = 0; (b = nextbyte(l, &i)) >= 0;)
		h = (h ^ b)*16777619U;
	h ^= h>>15;
	for(c = hash[h & (nhash-1)]; c != nil; c = c->next)
		if(c->hash == h && same(c->line, l))
			break;
	if(c == nil){
		c = &classes[nclasses];
		c->line = l;
		c->hash = h;
		c->n = nclasses++;
		c->in[0] = c->in[1] = 0;
		c->next = hash[h & (nhash-1)];
		hash[h & (nhash-1)] = c;
	}
	c->in[which]++;
	l->class = c->n;
}

/* the lines that could match something, to compare; the rest are changed */
static void
setaside(File *f, int other)
{
	Line *l;

	f->class = emalloc(f->nline*sizeof f->class[0]);
	f->which = emalloc(f->nline*sizeof f->which[0]);
	f->nclass = 0;
	for(long i = 0; i < f->nline; i++){
		l = &f->line[i];
		if(classes[l->class].in[other] == 0)
			l->changed = 1;
		else{
			f->class[f->nclass] = l->class;
			f->which[f->nclass++] = i;
		}
	}
}

/*
 * A point on a shortest way from (0, 0) to (n, m) of a and b, met by
 * going from both ends at once: vf[k] is the furthest x on diagonal k =
 * x-y with the differences so far, and vb[k] the same from the far end,
 * both strings backwards. The point is strictly between the ends, since
 * the strings have at least two differences.
 */
static void
middle(int *a, long n, int *b, long m, long *xp, long *yp)
{
	long delta, d, k, x, y, best;
	int *v, odd, back;

	delta = n - m;
	odd = delta & 1;
	for(k = -m-1; k <= n+1; k++)
		vf[k] = vb[k] = Unreached;
	for(d = 0;; d++){
		for(back = 0; back <= 1; back++){
			v = back ? vb : vf;
			for(k = -d; k <= d; k += 2){
				if(k < -m || k > n)
					continue;
				x = d == 0 ? 0 : v[k-1]+1 > v[k+1] ? v[k-1]+1 : v[k+1];
				y = x - k;
				if(x < 0 || x > n || y < 0 || y > m){
					v[k] = Unreached;
					continue;
				}
				if(!back)
					while(x < n && y < m && a[x] == b[y]){
						x++;
						y++;
					}
				else
					while(x < n && y < m && a[n-1-x] == b[m-1-y]){
						x++;
						y++;
					}
				v[k] = x;
				/* do the two meet on this diagonal, as each is when the other's turn comes? */
				if(back == odd || delta-k < -m || delta-k > n)
					continue;
				if((back ? vf : vb)[delta-k] + x >= n){
					*xp = back ? n - x : x;
					*yp = back ? m - y : y;
					return;
				}
			}
		}
		if(d < Maxcost)
			continue;
		best = -1;
		for(back = 0; back <= 1; back++){
			v = back ? vb : vf;
			for(k = -d; k <= d; k += 2){
				if(k < -m || k > n || v[k] < 0)
					continue;
				x = v[k];
				y = x - k;
				if(x + y > best){
					best = x + y;
					*xp = back ? n - x : x;
					*yp = back ? m - y : y;
				}
			}
		}
		return;
	}
}

static void
compare(long a0, long a1, long b0, long b1)
{
	int *a, *b;
	long x, y;

	a = f[0].class;
	b = f[1].class;
	for(;;){
		while(a0 < a1 && b0 < b1 && a[a0] == b[b0]){
			a0++;
			b0++;
		}
		while(a0 < a1 && b0 < b1 && a[a1-1] == b[b1-1]){
			a1--;
			b1--;
		}
		if(a0 == a1 || b0 == b1)
			break;
		middle(a + a0, a1 - a0, b + b0, b1 - b0, &x, &y);
		compare(a0, a0 + x, b0, b0 + y);
		a0 += x;
		b0 += y;
	}
	for(; a0 < a1; a0++)
		f[0].line[f[0].which[a0]].changed = 1;
	for(; b0 < b1; b0++)
		f[1].line[f[1].which[b0]].changed = 1;
}

/*
 * A run of changed lines whose last is the same as the line before it
 * could as well be one line earlier, and the reverse; as late as it can
 * be reads best, unless that joins it to the next.
 */
static void
settle(File *f, File *g)
{
	long i, j, e;

	j = 0;
	for(i = 0; i < f->nline; i = e){
		if(!f->line[i].changed){
			while(g->line[j].changed)
				j++;
			j++;
			e = i+1;
			continue;
		}
		for(e = i; e < f->nline && f->line[e].changed; e++)
			;
		/* only if nothing changes in the other file here */
		if(j < g->nline && g->line[j].changed)
			continue;
		while(e < f->nline && !f->line[e].changed && f->line[i].class == f->line[e].class
		&& !(e+1 < f->nline && f->line[e+1].changed) && !(j+1 < g->nline && g->line[j+1].changed)){
			f->line[i++].changed = 0;
			f->line[e++].changed = 1;
			j++;
		}
	}
}

static Hunk*
hunks(long *np)
{
	Hunk *h;
	long i, j, n, max;

	n = 0;
	max = 0;
	h = nil;
	i = j = 0;
	while(i < f[0].nline || j < f[1].nline){
		if((i >= f[0].nline || !f[0].line[i].changed) && (j >= f[1].nline || !f[1].line[j].changed)){
			i++;
			j++;
			continue;
		}
		if(n == max){
			max = max != 0 ? 2*max : 64;
			if((h = realloc(h, max*sizeof h[0])) == nil){
				fprint(2, "diff: out of memory\n");
				exits("error");
			}
		}
		h[n].a0 = i;
		h[n].b0 = j;
		while(i < f[0].nline && f[0].line[i].changed)
			i++;
		while(j < f[1].nline && f[1].line[j].changed)
			j++;
		h[n].a1 = i;
		h[n++].b1 = j;
	}
	*np = n;
	return h;
}

static void
show(File *f, long i, char *mark)
{
	Line *l;

	l = &f->line[i];
	Bprint(&out, "%s", mark);
	Bwrite(&out, l->s, l->len);
	if(l->s[l->len-1] != '\n')
		Bprint(&out, "\n\\ No newline at end of file\n");
}

static void
range(long i, long j)
{
	if(j - i <= 1)
		Bprint(&out, "%ld", j);
	else
		Bprint(&out, "%ld,%ld", i + 1, j);
}

static void
normal(Hunk *h, long n)
{
	for(; n > 0; n--, h++){
		range(h->a0, h->a1);
		Bprint(&out, "%c", h->a0 == h->a1 ? 'a' : h->b0 == h->b1 ? 'd' : 'c');
		range(h->b0, h->b1);
		Bprint(&out, "\n");
		for(long i = h->a0; i < h->a1; i++)
			show(&f[0], i, "< ");
		if(h->a0 != h->a1 && h->b0 != h->b1)
			Bprint(&out, "---\n");
		for(long i = h->b0; i < h->b1; i++)
			show(&f[1], i, "> ");
	}
}

/* from the last, so that each one's line numbers are still right */
static void
script(Hunk *h, long n)
{
	Line *l;
	int open;

	while(n-- > 0){
		range(h[n].a0, h[n].a1);
		if(h[n].b0 == h[n].b1){
			Bprint(&out, "d\n");
			continue;
		}
		Bprint(&out, "%s\n", h[n].a0 == h[n].a1 ? "a" : "c");
		open = 1;
		for(long i = h[n].b0; i < h[n].b1; i++){
			l = &f[1].line[i];
			if(!open)
				Bprint(&out, "a\n");
			open = 1;
			/* a line that's just a dot would end the text: put in as two, and one taken away */
			if(l->s[0] == '.' && (l->len == 1 || (l->len == 2 && l->s[1] == '\n'))){
				Bprint(&out, "..\n.\ns/.//\n");
				open = 0;
				continue;
			}
			Bwrite(&out, l->s, l->len);
			if(l->s[l->len-1] != '\n')
				Bprint(&out, "\n");
		}
		if(open)
			Bprint(&out, ".\n");
	}
}

static void
urange(long i, long n)
{
	Bprint(&out, "%ld", n != 0 ? i + 1 : i);
	if(n != 1)
		Bprint(&out, ",%ld", n);
}

static void
unified(Hunk *h, long n)
{
	long a, a1, b, k, e;

	Bprint(&out, "--- %s\n+++ %s\n", f[0].name, f[1].name);
	for(k = 0; k < n; k = e){
		/* as many as have their context between them */
		for(e = k+1; e < n && h[e].a0 - h[e-1].a1 <= 2*Context; e++)
			;
		a = h[k].a0 > Context ? h[k].a0 - Context : 0;
		b = h[k].b0 - (h[k].a0 - a);
		a1 = h[e-1].a1 + Context < f[0].nline ? h[e-1].a1 + Context : f[0].nline;
		Bprint(&out, "@@ -");
		urange(a, a1 - a);
		Bprint(&out, " +");
		urange(b, h[e-1].b1 + (a1 - h[e-1].a1) - b);
		Bprint(&out, " @@\n");
		for(; k < e; k++){
			while(a < h[k].a0)
				show(&f[0], a++, " ");
			while(a < h[k].a1)
				show(&f[0], a++, "-");
			for(b = h[k].b0; b < h[k].b1; b++)
				show(&f[1], b, "+");
		}
		while(a < a1)
			show(&f[0], a++, " ");
	}
}

static void
freefile(File *f)
{
	free(f->text);
	free(f->line);
	free(f->class);
	free(f->which);
	memset(f, 0, sizeof *f);
}

/* what's printed before a directory's file's differences */
static void
header(char *a, char *b)
{
	Bprint(&out, "diff ");
	if(bflag || eflag || uflag || wflag)
		Bprint(&out, "-%s%s%s%s ", bflag ? "b" : "", eflag ? "e" : "", uflag ? "u" : "", wflag ? "w" : "");
	Bprint(&out, "%s %s\n", a, b);
}

static void
difffiles(char *a, char *b, int head)
{
	Hunk *h;
	int *mem;
	long n, total;

	load(&f[0], a);
	load(&f[1], b);
	if(f[0].len < 0 || f[1].len < 0)
		goto Done;
	if(f[0].len == f[1].len && memcmp(f[0].text, f[1].text, f[0].len) == 0)
		goto Done;
	if(memchr(f[0].text, 0, f[0].len) != nil || memchr(f[1].text, 0, f[1].len) != nil){
		Bprint(&out, "binary files %s %s differ\n", a, b);
		differ = 1;
		goto Done;
	}
	lines(&f[0]);
	lines(&f[1]);
	total = f[0].nline + f[1].nline;
	classes = emalloc(total*sizeof classes[0]);
	nclasses = 0;
	for(nhash = 64; nhash < (u32)total; nhash *= 2)
		;
	hash = emalloc(nhash*sizeof hash[0]);
	memset(hash, 0, nhash*sizeof hash[0]);
	for(int w = 0; w < 2; w++)
		for(long i = 0; i < f[w].nline; i++)
			classify(&f[w].line[i], w);
	setaside(&f[0], 1);
	setaside(&f[1], 0);
	/* diagonals -m-1 to n+1 of each */
	n = f[0].nclass + f[1].nclass + 3;
	mem = emalloc(2*n*sizeof mem[0]);
	vf = mem + f[1].nclass + 1;
	vb = vf + n;
	compare(0, f[0].nclass, 0, f[1].nclass);
	free(mem);
	free(hash);
	free(classes);
	settle(&f[0], &f[1]);
	settle(&f[1], &f[0]);
	h = hunks(&n);
	if(n != 0){
		differ = 1;
		if(head)
			header(a, b);
		if(eflag)
			script(h, n);
		else if(uflag)
			unified(h, n);
		else
			normal(h, n);
	}
	free(h);
Done:
	freefile(&f[0]);
	freefile(&f[1]);
}

static char*
join(char *dir, char *name)
{
	char *s;

	s = smprint("%s%s%s", dir, dir[0] != 0 && dir[strlen(dir)-1] == '/' ? "" : "/", name);
	if(s == nil)
		emalloc((usize)-1);
	return s;
}

static int
cmpname(const void *a, const void *b)
{
	return strcmp(((Dir*)a)->name, ((Dir*)b)->name);
}

/* a directory's entries in order, each name once; -1 if it can't be read */
static long
entries(char *name, Dir **dp)
{
	Dir *d;
	long n, k;
	int fd;

	if((fd = open(name, OREAD)) < 0){
		fail(name);
		return -1;
	}
	n = dirread(fd, &d);
	close(fd);
	if(n < 0){
		fail(name);
		return -1;
	}
	qsort(d, n, sizeof d[0], cmpname);
	k = 0;
	for(long i = 0; i < n; i++)
		if(k == 0 || strcmp(d[k-1].name, d[i].name) != 0)
			d[k++] = d[i];
	*dp = d;
	return k;
}

static void
only(char *dir, char *name)
{
	Bprint(&out, "only in %s: %s\n", dir, name);
	differ = 1;
}

static void
diffdirs(char *a, char *b)
{
	Dir *da, *db;
	char *na, *nb;
	long i, j, n, m;
	int c;

	if((n = entries(a, &da)) < 0)
		return;
	if((m = entries(b, &db)) < 0){
		free(da);
		return;
	}
	for(i = j = 0; i < n || j < m;){
		c = i >= n ? 1 : j >= m ? -1 : strcmp(da[i].name, db[j].name);
		if(c < 0)
			only(a, da[i++].name);
		else if(c > 0)
			only(b, db[j++].name);
		else{
			na = join(a, da[i++].name);
			nb = join(b, db[j++].name);
			diff(na, nb, 1);
			free(na);
			free(nb);
		}
	}
	free(da);
	free(db);
}

static char*
basename(char *name)
{
	char *p;

	p = strrchr(name, '/');
	return p != nil ? p+1 : name;
}

/* depth: how far into directories this is */
static void
diff(char *a, char *b, int depth)
{
	Dir d;
	char *s;
	int ad, bd;

	ad = bd = 0;
	if(strcmp(a, "-") != 0){
		if(dirstat(a, &d) < 0){
			fail(a);
			return;
		}
		ad = (d.mode & DMDIR) != 0;
	}
	if(strcmp(b, "-") != 0){
		if(dirstat(b, &d) < 0){
			fail(b);
			return;
		}
		bd = (d.mode & DMDIR) != 0;
	}
	if(ad && bd){
		if(depth == 0 || rflag)
			diffdirs(a, b);
		else
			Bprint(&out, "common subdirectories: %s and %s\n", a, b);
		return;
	}
	if(ad == bd){
		difffiles(a, b, depth > 0);
		return;
	}
	if(depth > 0){
		Bprint(&out, "%s is %s, %s %s\n", a, ad ? "a directory" : "a file", b, bd ? "a directory" : "a file");
		differ = 1;
		return;
	}
	/* a file and a directory: the file of its name there */
	s = ad ? join(a, basename(b)) : join(b, basename(a));
	if(ad)
		diff(s, b, depth);
	else
		diff(a, s, depth);
	free(s);
}

void
main(int argc, char *argv[])
{
	ARGBEGIN{
	case 'b':
		bflag = 1;
		break;
	case 'e':
		eflag = 1;
		break;
	case 'r':
		rflag = 1;
		break;
	case 'u':
		uflag = 1;
		break;
	case 'w':
		wflag = 1;
		break;
	default:
		goto Usage;
	}ARGEND
	if(argc != 2 || (eflag && uflag) || (strcmp(argv[0], "-") == 0 && strcmp(argv[1], "-") == 0))
		goto Usage;
	Binit(&out, 1, OWRITE);
	diff(argv[0], argv[1], 0);
	Bterm(&out);
	exits(trouble ? "error" : differ ? "some" : nil);
Usage:
	fprint(2, "usage: diff [-beruw] file1 file2\n");
	exits("usage");
}
