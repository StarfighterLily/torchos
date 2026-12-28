#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * sort [-cfnru] [-t char] [-k from[,to]]... [-o file] [file...]: all the
 * lines in order. It's a merge sort, so lines that compare the same stay
 * in the order they came; everything is in memory. -k compares fields: a
 * field is what's between blanks, or with -t between two of the
 * character. Numbers are compared as they're written, so they may have
 * any number of digits.
 */

typedef struct Line Line;
struct Line {
	char	*s;
	usize	n;
};

typedef struct Key Key;
struct Key {
	long	from;		/* counted from 1; 0: the whole line */
	long	fromc;
	long	to;		/* 0: to the end */
	long	toc;		/* 0: the field's end */
	int	own;		/* it has flags of its own */
	int	fold;
	int	num;
	int	rev;
};

/* a number as it's written: no zeros in front of the whole part, nor after the fraction */
typedef struct Num Num;
struct Num {
	int	neg;
	char	*w;
	usize	nw;
	char	*f;
	usize	nf;
};

static char *buf;
static usize nbuf, size;
static Line *line, *spare;
static usize nline;
static Key whole;
static Key *key;
static int nkey;
static int cflag, uflag;
static char *sep;		/* -t's character */
static int nsep;

static noreturn void
usage(void)
{
	fprint(2, "usage: sort [-cfnru] [-t char] [-k from[,to]] [-o file] [file...]\n");
	exits("usage");
}

static noreturn void
nomem(void)
{
	sysfatal("out of memory");
}

static int
isblank(int c)
{
	return c == ' ' || c == '\t';
}

/* field f of the line, counted from 1: where it starts, *end where it ends */
static char*
field(Line *l, long f, char **end)
{
	char *p, *q, *e;

	p = l->s;
	e = p + l->n;
	if(sep == nil){
		for(;;){
			while(p < e && isblank(*p))
				p++;
			for(q = p; q < e && !isblank(*q); q++)
				;
			if(--f == 0 || p == e)
				break;
			p = q;
		}
		*end = q;
		return p;
	}
	for(;;){
		for(q = p; q < e && (e - q < nsep || memcmp(q, sep, nsep) != 0); q++)
			;
		if(--f == 0){
			*end = q;
			return p;
		}
		if(q == e){
			*end = e;
			return e;
		}
		p = q + nsep;
	}
}

/* n characters on from p, not past e */
static char*
skip(char *p, char *e, long n)
{
	Rune r;

	for(; n > 0 && p < e; n--)
		p += (uchar)*p < Runeself || !fullrune(p, e - p) ? 1 : chartorune(&r, p);
	return p;
}

static Line
part(Line *l, Key *k)
{
	Line r;
	char *p, *e, *end;

	if(k->from == 0)
		return *l;
	p = field(l, k->from, &end);
	p = skip(p, end, k->fromc - 1);
	e = l->s + l->n;
	if(k->to != 0){
		e = field(l, k->to, &end);
		e = k->toc != 0 ? skip(e, end, k->toc) : end;
	}
	r.s = p;
	r.n = e > p ? e - p : 0;
	return r;
}

static Num
number(Line *l)
{
	Num r;
	char *p, *e;

	p = l->s;
	e = p + l->n;
	while(p < e && isblank(*p))
		p++;
	r.neg = p < e && *p == '-';
	if(p < e && (*p == '-' || *p == '+'))
		p++;
	while(p < e && *p == '0')
		p++;
	for(r.w = p; p < e && *p >= '0' && *p <= '9'; p++)
		;
	r.nw = p - r.w;
	if(p < e && *p == '.')
		p++;
	for(r.f = p; p < e && *p >= '0' && *p <= '9'; p++)
		;
	while(p > r.f && p[-1] == '0')
		p--;
	r.nf = p - r.f;
	if(r.nw == 0 && r.nf == 0)
		r.neg = 0;
	return r;
}

static int
bytes(char *a, usize na, char *b, usize nb)
{
	int c;

	c = memcmp(a, b, na < nb ? na : nb);
	return c != 0 ? c : na < nb ? -1 : na > nb;
}

static int
upper(int c)
{
	return c >= 'a' && c <= 'z' ? c + 'A' - 'a' : c;
}

static int
cmpkey(Line *a, Line *b, Key *k)
{
	Line x, y;
	Num m, n;
	int c, d;

	x = part(a, k);
	y = part(b, k);
	if(k->num){
		m = number(&x);
		n = number(&y);
		if(m.neg != n.neg)
			return m.neg ? -1 : 1;
		if(m.nw != n.nw)
			c = m.nw < n.nw ? -1 : 1;
		else if((c = memcmp(m.w, n.w, m.nw)) == 0)
			c = bytes(m.f, m.nf, n.f, n.nf);
		return m.neg ? -c : c;
	}
	if(!k->fold)
		return bytes(x.s, x.n, y.s, y.n);
	for(usize i = 0; i < x.n && i < y.n; i++){
		c = upper((uchar)x.s[i]);
		d = upper((uchar)y.s[i]);
		if(c != d)
			return c - d;
	}
	return x.n < y.n ? -1 : x.n > y.n;
}

static int
cmp(Line *a, Line *b)
{
	int c;

	for(int i = 0; i < nkey; i++)
		if((c = cmpkey(a, b, &key[i])) != 0)
			return key[i].rev ? -c : c;
	return 0;
}

static void
mergesort(Line *l, Line *t, usize n)
{
	usize h, i, j, k;

	if(n < 2)
		return;
	h = n/2;
	mergesort(l, t, h);
	mergesort(l + h, t, n - h);
	if(cmp(&l[h-1], &l[h]) <= 0)
		return;
	memmove(t, l, h*sizeof *l);
	k = 0;
	for(i = 0, j = h; i < h && j < n; )
		l[k++] = cmp(&t[i], &l[j]) <= 0 ? t[i++] : l[j++];
	while(i < h)
		l[k++] = t[i++];
}

static void
add(int fd, char *name)
{
	char *p;
	long n;

	for(;;){
		if(size - nbuf < Bsize){
			if((p = realloc(buf, 2*size + 2*Bsize)) == nil)
				nomem();
			buf = p;
			size = 2*size + 2*Bsize;
		}
		if((n = read(fd, buf + nbuf, size - nbuf - 1)) <= 0)
			break;
		nbuf += n;
	}
	if(n < 0)
		sysfatal("error reading %s: %r", name);
	/* one more line, if the file's last has no newline */
	if(nbuf > 0 && buf[nbuf-1] != '\n')
		buf[nbuf++] = '\n';
}

static void
split(void)
{
	char *p, *q;

	for(usize i = 0; i < nbuf; i++)
		if(buf[i] == '\n')
			nline++;
	line = malloc((nline + 1)*sizeof *line);
	spare = malloc((nline/2 + 1)*sizeof *spare);
	if(line == nil || spare == nil)
		nomem();
	p = buf;
	for(usize i = 0; i < nline; i++){
		q = memchr(p, '\n', buf + nbuf - p);
		line[i].s = p;
		line[i].n = q - p;
		p = q + 1;
	}
}

static void
flag(Key *k, int c)
{
	k->own = 1;
	switch(c){
	case 'f':
		k->fold = 1;
		break;
	case 'n':
		k->num = 1;
		break;
	case 'r':
		k->rev = 1;
		break;
	}
}

static char*
count(char *s, long *n)
{
	if(*s < '1' || *s > '9')
		usage();
	for(*n = 0; *s >= '0' && *s <= '9'; s++)
		if(*n < 1000000)
			*n = *n*10 + *s - '0';
	return s;
}

/* field[.character][flags][,field[.character][flags]] */
static void
addkey(char *s)
{
	Key k, *p;

	memset(&k, 0, sizeof k);
	k.fromc = 1;
	s = count(s, &k.from);
	if(*s == '.')
		s = count(s + 1, &k.fromc);
	while(*s != 0 && strchr("fnr", *s) != nil)
		flag(&k, *s++);
	if(*s == ','){
		s = count(s + 1, &k.to);
		if(*s == '.')
			s = count(s + 1, &k.toc);
		while(*s != 0 && strchr("fnr", *s) != nil)
			flag(&k, *s++);
	}
	if(*s != 0)
		usage();
	if((p = realloc(key, (nkey + 1)*sizeof *p)) == nil)
		nomem();
	key = p;
	key[nkey++] = k;
}

static void
check(void)
{
	for(usize i = 1; i < nline; i++)
		if(cmp(&line[i-1], &line[i]) >= (uflag ? 0 : 1)){
			fprint(2, "sort: line %llu is out of order\n", (uvlong)i + 1);
			exits("out of order");
		}
	exits(nil);
}

void
main(int argc, char *argv[])
{
	static Biobuf out;
	char *ofile;
	Rune r;
	usize last;
	int fd;

	ofile = nil;
	ARGBEGIN{
	case 'c':
		cflag = 1;
		break;
	case 'f':
	case 'n':
	case 'r':
		flag(&whole, ARGC());
		break;
	case 'k':
		addkey(EARGF(usage()));
		break;
	case 'o':
		ofile = EARGF(usage());
		break;
	case 't':
		sep = EARGF(usage());
		if(strcmp(sep, "\\t") == 0)
			sep = "\t";
		nsep = chartorune(&r, sep);
		if(*sep == 0 || sep[nsep] != 0)
			usage();
		break;
	case 'u':
		uflag = 1;
		break;
	default:
		usage();
	}ARGEND
	if(nkey == 0){
		key = &whole;
		nkey = 1;
	}
	/* a key with no flags has the ones for them all */
	for(int i = 0; i < nkey; i++)
		if(!key[i].own){
			key[i].fold = whole.fold;
			key[i].num = whole.num;
			key[i].rev = whole.rev;
		}
	if(argc == 0)
		add(0, "<stdin>");
	for(; argc > 0; argc--, argv++){
		if((fd = open(*argv, OREAD)) < 0)
			sysfatal("%s: %r", *argv);
		add(fd, *argv);
		close(fd);
	}
	split();
	if(cflag)
		check();
	mergesort(line, spare, nline);
	/* the file may be one of those read, which is over by now */
	fd = 1;
	if(ofile != nil && (fd = create(ofile, OWRITE, 0666)) < 0)
		sysfatal("%s: %r", ofile);
	Binit(&out, fd, OWRITE);
	last = 0;
	for(usize i = 0; i < nline; i++){
		if(uflag && i > 0 && cmp(&line[last], &line[i]) == 0)
			continue;
		last = i;
		Bwrite(&out, line[i].s, line[i].n + 1);
	}
	if(Bterm(&out) < 0)
		sysfatal("write error: %r");
	exits(nil);
}
