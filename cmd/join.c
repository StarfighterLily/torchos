#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * join [-a n] [-v n] [-1 field] [-2 field] [-t char] file1 file2: a line
 * for each pair of lines, one from each file, that have the same field
 * (the first): the field, then the rest of the one and of the other.
 * Both files are in order of it, as sort leaves them. -a: file n's lines
 * that pair with none too; -v: only those.
 */

typedef struct Line Line;
struct Line {
	char	*s;
	int	n;
	char	*k;		/* the field they're joined by */
	int	nk;
};

typedef struct File File;
struct File {
	Biobuf	in;
	char	*name;
	int	key;
	int	alone;		/* -a or -v: its lines that pair with none */
	Line	*l;		/* the lines with the same field, */
	int	nl;
	int	al;
	Line	next;		/* and the one after them, if s isn't nil */
};

static File file[2];
static Biobuf out;
static int pairs = 1;
static char *sep;
static int nsep;

static noreturn void
usage(void)
{
	fprint(2, "usage: join [-a n] [-v n] [-1 field] [-2 field] [-t char] file1 file2\n");
	exits("usage");
}

static int
isblank(int c)
{
	return c == ' ' || c == '\t';
}

/* the field at *s, which is moved past it: 0 if there isn't one */
static int
field(char **s, char *e, char **f, int *n)
{
	char *p, *q;

	p = *s;
	if(p == nil)
		return 0;
	if(sep == nil){
		while(p < e && isblank(*p))
			p++;
		if(p == e)
			return 0;
		for(q = p; q < e && !isblank(*q); q++)
			;
		*s = q;
	}else{
		for(q = p; q < e && (e - q < nsep || memcmp(q, sep, nsep) != 0); q++)
			;
		*s = q < e ? q + nsep : nil;
	}
	*f = p;
	*n = q - p;
	return 1;
}

static int
cmp(Line *a, Line *b)
{
	int c;

	c = memcmp(a->k, b->k, a->nk < b->nk ? a->nk : b->nk);
	return c != 0 ? c : a->nk - b->nk;
}

static void
getline(File *f)
{
	Line l;
	char *p, *s;
	int n;

	memset(&l, 0, sizeof l);
	if((l.s = Brdstr(&f->in, '\n', 1)) != nil){
		l.n = Blinelen(&f->in);
		l.k = l.s + l.n;
		p = l.s;
		for(int i = 1; field(&p, l.s + l.n, &s, &n); i++)
			if(i == f->key){
				l.k = s;
				l.nk = n;
				break;
			}
	}else if(f->in.eof == 0)
		sysfatal("%s: a line too long: %r", f->name);
	else if(f->in.eof < 0)
		sysfatal("error reading %s: %r", f->name);
	f->next = l;
}

/* the next lines that have the same field: 0 at the end */
static int
group(File *f)
{
	Line *p;

	for(int i = 0; i < f->nl; i++)
		free(f->l[i].s);
	f->nl = 0;
	if(f->next.s == nil)
		return 0;
	do{
		if(f->nl == f->al){
			f->al = f->al*2 + 8;
			if((p = realloc(f->l, f->al*sizeof *p)) == nil)
				sysfatal("out of memory");
			f->l = p;
		}
		f->l[f->nl++] = f->next;
		getline(f);
	}while(f->next.s != nil && cmp(&f->next, &f->l[0]) == 0);
	if(f->next.s != nil && cmp(&f->next, &f->l[0]) < 0){
		Bflush(&out);
		sysfatal("%s isn't in order (sort it by the field)", f->name);
	}
	return 1;
}

static void
space(void)
{
	if(sep != nil)
		Bwrite(&out, sep, nsep);
	else
		Bputc(&out, ' ');
}

static void
rest(Line *l, int key)
{
	char *p, *s;
	int n;

	p = l->s;
	for(int i = 1; field(&p, l->s + l->n, &s, &n); i++)
		if(i != key){
			space();
			Bwrite(&out, s, n);
		}
}

static void
alone(File *f)
{
	if(f->alone)
		for(int i = 0; i < f->nl; i++){
			Bwrite(&out, f->l[i].k, f->l[i].nk);
			rest(&f->l[i], f->key);
			Bputc(&out, '\n');
		}
}

static void
join(void)
{
	File *f, *g;
	int more, gmore, c;

	f = &file[0];
	g = &file[1];
	getline(f);
	getline(g);
	more = group(f);
	gmore = group(g);
	while(more || gmore){
		c = !more ? 1 : !gmore ? -1 : cmp(&f->l[0], &g->l[0]);
		if(c < 0)
			alone(f);
		else if(c > 0)
			alone(g);
		else if(pairs)
			for(int i = 0; i < f->nl; i++)
				for(int j = 0; j < g->nl; j++){
					Bwrite(&out, f->l[i].k, f->l[i].nk);
					rest(&f->l[i], f->key);
					rest(&g->l[j], g->key);
					Bputc(&out, '\n');
				}
		if(c <= 0)
			more = group(f);
		if(c >= 0)
			gmore = group(g);
	}
}

static File*
which(char *s)
{
	if((s[0] != '1' && s[0] != '2') || s[1] != 0)
		usage();
	return &file[s[0] - '1'];
}

static int
number(char *s)
{
	int n;

	if((n = atoi(s)) <= 0)
		usage();
	return n;
}

void
main(int argc, char *argv[])
{
	Rune r;
	int fd;

	file[0].key = file[1].key = 1;
	ARGBEGIN{
	case 'v':
		pairs = 0;
		which(EARGF(usage()))->alone = 1;
		break;
	case 'a':
		which(EARGF(usage()))->alone = 1;
		break;
	case '1':
		file[0].key = number(EARGF(usage()));
		break;
	case '2':
		file[1].key = number(EARGF(usage()));
		break;
	case 't':
		sep = EARGF(usage());
		if(strcmp(sep, "\\t") == 0)
			sep = "\t";
		nsep = chartorune(&r, sep);
		if(*sep == 0 || sep[nsep] != 0)
			usage();
		break;
	default:
		usage();
	}ARGEND
	if(argc != 2)
		usage();
	for(int i = 0; i < 2; i++){
		file[i].name = argv[i];
		fd = 0;
		if(strcmp(argv[i], "-") != 0 && (fd = open(argv[i], OREAD)) < 0)
			sysfatal("%s: %r", argv[i]);
		Binit(&file[i].in, fd, OREAD);
	}
	Binit(&out, 1, OWRITE);
	join();
	if(Bterm(&out) < 0)
		sysfatal("write error: %r");
	exits(nil);
}
