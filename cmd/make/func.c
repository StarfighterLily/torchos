/*
 * func.c: what's between $( and ) when it's a function: GNU make's for
 * text and file names, if, or, and, foreach, call and shell. The rest of
 * GNU's (eval, file, origin...) are errors.
 */
#include <u.h>
#include <libc.h>
#include "make.h"

typedef struct Func Func;
typedef struct Frame Frame;

struct Func {
	char	*name;
	int	min;
	int	max;		/* a comma after the last argument is part of it; 0: as many as there are */
	int	lazy;		/* its arguments aren't expanded before it's called */
	void	(*fn)(Buf*, List*, Node*);
};

struct Frame {
	Frame	*up;
	List	*arg;
};

static Frame	*frame;		/* the call being expanded */

int
isglob(char *s)
{
	for(; *s != 0; s++)
		if(*s == '*' || *s == '?' || *s == '[')
			return 1;
	return 0;
}

/* [a-z], [!a-z] or [^a-z] at p: does it have c? *end is after it; -1 if it has no ] */
static int
inclass(char *p, int c, char **end)
{
	int not, found;
	char *s;

	s = p + 1;
	not = *s == '!' || *s == '^';
	if(not)
		s++;
	found = 0;
	for(p = s; *s != 0 && (*s != ']' || s == p); s++)
		if(s[1] == '-' && s[2] != ']' && s[2] != 0){
			if((uchar)s[0] <= c && c <= (uchar)s[2])
				found = 1;
			s += 2;
		}else if((uchar)*s == c)
			found = 1;
	if(*s == 0)
		return -1;
	*end = s + 1;
	return found != not;
}

static int
gmatch(char *p, char *s)
{
	char *end;
	int r;

	for(; *p != 0; p++, s++){
		if(*p == '*'){
			while(*p == '*')
				p++;
			for(; *s != 0; s++)
				if(gmatch(p, s))
					return 1;
			return *p == 0;
		}
		if(*s == 0)
			return 0;
		if(*p == '[' && (r = inclass(p, (uchar)*s, &end)) >= 0){
			if(r == 0)
				return 0;
			p = end - 1;
		}else if(*p != '?' && *p != *s)
			return 0;
	}
	return *s == 0;
}

static char*
join(char *a, char *b, char *c)
{
	Buf x;

	x = (Buf){nil, 0, 0};
	bufs(&x, a);
	bufs(&x, b);
	bufs(&x, c);
	return x.s;
}

/* the files that are dir (empty, or ending in a slash) and then something pat matches */
static void
globin(List *l, char *dir, char *pat)
{
	List names;
	File f;
	char *slash, *part, *path;
	int i;

	if((slash = strchr(pat, '/')) == nil)
		part = estrdup(pat);
	else
		part = estrndup(pat, slash - pat);
	if(slash != nil)
		slash++;
	names = (List){nil, 0, 0};
	if(!isglob(part))
		listadd(&names, estrdup(part));
	else
		osreaddir(*dir != 0 ? dir : ".", &names);
	for(i = 0; i < names.n; i++){
		if(isglob(part) && (!gmatch(part, names.w[i]) || (names.w[i][0] == '.' && part[0] != '.')))
			continue;
		path = join(dir, names.w[i], slash != nil ? "/" : "");
		if(slash != nil && *slash != 0){
			globin(l, path, slash);
			free(path);
		}else if(osstat(path, &f) == 0 && f.exists)
			listadd(l, path);
		else
			free(path);
	}
	listfree(&names);
	free(part);
}

/* the files a pattern matches, in order; one that isn't a pattern is itself, if it's there */
void
glob(List *l, char *pat)
{
	List found;
	int i;

	found = (List){nil, 0, 0};
	globin(&found, "", pat);
	listsort(&found);
	for(i = 0; i < found.n; i++)
		listadd(l, found.w[i]);
	free(found.w);
}

static void
putword(Buf *b, int *some, char *s, long n)
{
	if((*some)++ > 0)
		bufc(b, ' ');
	bufn(b, s, n);
}

static void
patsubst(Buf *b, char *from, char *to, char *text)
{
	char *w, *stem, *s;
	long n, nstem;
	int some;

	some = 0;
	while((w = nextword(&text, &n)) != nil){
		if(!pmatch(from, w, n, &stem, &nstem)){
			putword(b, &some, w, n);
			continue;
		}
		s = psubst(to, stem, nstem);
		putword(b, &some, s, strlen(s));
		free(s);
	}
}

/* $(name:from=to): from and to are ends of words unless they have a % */
void
substref(Buf *b, char *val, char *from, char *to)
{
	char *f, *t;

	if(strchr(from, '%') != nil){
		patsubst(b, from, to, val);
		return;
	}
	f = join("%", from, "");
	t = join("%", to, "");
	patsubst(b, f, t, val);
	free(f);
	free(t);
}

static void
fsubst(Buf *b, List *a, Node *n)
{
	char *s, *p;
	long len;

	USED(n);
	s = a->w[2];
	len = strlen(a->w[0]);
	if(len == 0){
		bufs(b, s);
		bufs(b, a->w[1]);
		return;
	}
	while((p = strstr(s, a->w[0])) != nil){
		bufn(b, s, p - s);
		bufs(b, a->w[1]);
		s = p + len;
	}
	bufs(b, s);
}

static void
fpatsubst(Buf *b, List *a, Node *n)
{
	USED(n);
	patsubst(b, a->w[0], a->w[1], a->w[2]);
}

static void
fstrip(Buf *b, List *a, Node *n)
{
	char *w, *s;
	long len;
	int some;

	USED(n);
	some = 0;
	for(s = a->w[0]; (w = nextword(&s, &len)) != nil;)
		putword(b, &some, w, len);
}

static void
ffindstring(Buf *b, List *a, Node *n)
{
	USED(n);
	if(strstr(a->w[1], a->w[0]) != nil)
		bufs(b, a->w[0]);
}

static void
filter(Buf *b, List *a, int want)
{
	List pat;
	char *s, *w, *stem;
	long n, nstem;
	int i, some;

	pat = (List){nil, 0, 0};
	words(&pat, a->w[0]);
	some = 0;
	for(s = a->w[1]; (w = nextword(&s, &n)) != nil;){
		for(i = 0; i < pat.n; i++)
			if(pmatch(pat.w[i], w, n, &stem, &nstem))
				break;
		if((i < pat.n) == want)
			putword(b, &some, w, n);
	}
	listfree(&pat);
}

static void
ffilter(Buf *b, List *a, Node *n)
{
	USED(n);
	filter(b, a, 1);
}

static void
ffilterout(Buf *b, List *a, Node *n)
{
	USED(n);
	filter(b, a, 0);
}

static void
fsort(Buf *b, List *a, Node *n)
{
	List l;
	int i, some;

	USED(n);
	l = (List){nil, 0, 0};
	words(&l, a->w[0]);
	listsort(&l);
	some = 0;
	for(i = 0; i < l.n; i++)
		if(i == 0 || strcmp(l.w[i], l.w[i-1]) != 0)
			putword(b, &some, l.w[i], strlen(l.w[i]));
	listfree(&l);
}

static long
number(char *s)
{
	char *e;
	long n;

	s = skipblank(s);
	n = strtol(s, &e, 10);
	if(e == s || *skipblank(e) != 0 || n < 0)
		fatalat(here, "%s isn't a number", *s != 0 ? s : "nothing");
	return n;
}

static void
range(Buf *b, char *s, long from, long to)
{
	char *w;
	long i, n;
	int some;

	some = 0;
	for(i = 1; i <= to && (w = nextword(&s, &n)) != nil; i++)
		if(i >= from)
			putword(b, &some, w, n);
}

static void
fword(Buf *b, List *a, Node *n)
{
	long i;

	USED(n);
	if((i = number(a->w[0])) == 0)
		fatalat(here, "$(word): words are counted from 1");
	range(b, a->w[1], i, i);
}

static void
fwordlist(Buf *b, List *a, Node *n)
{
	long i;

	USED(n);
	if((i = number(a->w[0])) == 0)
		fatalat(here, "$(wordlist): words are counted from 1");
	range(b, a->w[2], i, number(a->w[1]));
}

static void
fwords(Buf *b, List *a, Node *n)
{
	char num[16], *s;
	long len;
	int i;

	USED(n);
	i = 0;
	for(s = a->w[0]; nextword(&s, &len) != nil;)
		i++;
	snprint(num, sizeof num, "%d", i);
	bufs(b, num);
}

static void
ffirstword(Buf *b, List *a, Node *n)
{
	USED(n);
	range(b, a->w[0], 1, 1);
}

static void
flastword(Buf *b, List *a, Node *n)
{
	char *s, *w, *last;
	long len, nlast;

	USED(n);
	last = nil;
	nlast = 0;
	for(s = a->w[0]; (w = nextword(&s, &len)) != nil;){
		last = w;
		nlast = len;
	}
	if(last != nil)
		bufn(b, last, nlast);
}

/* each word's part: 'd' its directory, 'f' the rest, 's' its suffix, 'b' all but that */
static void
parts(Buf *b, char *s, int which)
{
	char *w, *p, *base, *dot;
	long n;
	int some;

	some = 0;
	while((w = nextword(&s, &n)) != nil){
		base = w;
		dot = nil;
		for(p = w; p < w + n; p++)
			if(*p == '/'){
				base = p + 1;
				dot = nil;
			}else if(*p == '.')
				dot = p;
		switch(which){
		case 'd':
			if(base == w)
				putword(b, &some, "./", 2);
			else
				putword(b, &some, w, base - w);
			break;
		case 'f':
			putword(b, &some, base, w + n - base);
			break;
		case 's':
			if(dot != nil)
				putword(b, &some, dot, w + n - dot);
			break;
		case 'b':
			putword(b, &some, w, dot != nil ? dot - w : n);
			break;
		}
	}
}

static void
fdir(Buf *b, List *a, Node *n)
{
	USED(n);
	parts(b, a->w[0], 'd');
}

static void
fnotdir(Buf *b, List *a, Node *n)
{
	USED(n);
	parts(b, a->w[0], 'f');
}

static void
fsuffix(Buf *b, List *a, Node *n)
{
	USED(n);
	parts(b, a->w[0], 's');
}

static void
fbasename(Buf *b, List *a, Node *n)
{
	USED(n);
	parts(b, a->w[0], 'b');
}

static void
affix(Buf *b, char *before, char *s, char *after)
{
	char *w;
	long n;
	int some;

	some = 0;
	while((w = nextword(&s, &n)) != nil){
		putword(b, &some, before, strlen(before));
		bufn(b, w, n);
		bufs(b, after);
	}
}

static void
faddprefix(Buf *b, List *a, Node *n)
{
	USED(n);
	affix(b, a->w[0], a->w[1], "");
}

static void
faddsuffix(Buf *b, List *a, Node *n)
{
	USED(n);
	affix(b, "", a->w[1], a->w[0]);
}

static void
fjoin(Buf *b, List *a, Node *n)
{
	char *s, *t, *w, *x;
	long nw, nx;
	int some;

	USED(n);
	some = 0;
	s = a->w[0];
	t = a->w[1];
	for(;;){
		w = nextword(&s, &nw);
		x = nextword(&t, &nx);
		if(w == nil && x == nil)
			return;
		putword(b, &some, w != nil ? w : "", w != nil ? nw : 0);
		if(x != nil)
			bufn(b, x, nx);
	}
}

static void
fwildcard(Buf *b, List *a, Node *n)
{
	List pat, l;
	int i, some;

	USED(n);
	pat = (List){nil, 0, 0};
	l = (List){nil, 0, 0};
	words(&pat, a->w[0]);
	for(i = 0; i < pat.n; i++)
		glob(&l, pat.w[i]);
	some = 0;
	for(i = 0; i < l.n; i++)
		putword(b, &some, l.w[i], strlen(l.w[i]));
	listfree(&pat);
	listfree(&l);
}

/* a name from the root, with no . or .. left in it */
static void
fabspath(Buf *b, List *a, Node *n)
{
	List part;
	char *s, *w, *cwd, *full, *p;
	long len;
	int i, some;

	USED(n);
	cwd = oscwd();
	some = 0;
	for(s = a->w[0]; (w = nextword(&s, &len)) != nil;){
		full = *w == '/' ? estrdup("") : join(cwd, "/", "");
		w = estrndup(w, len);
		p = join(full, w, "");
		free(full);
		free(w);
		for(w = p; *w != 0; w++)
			if(*w == '/')
				*w = ' ';
		part = (List){nil, 0, 0};
		words(&part, p);
		free(p);
		putword(b, &some, "", 0);
		for(i = 0, len = 0; i < part.n; i++)
			if(strcmp(part.w[i], "..") == 0){
				if(len > 0)
					len--;
			}else if(strcmp(part.w[i], ".") != 0){
				p = part.w[len];
				part.w[len++] = part.w[i];
				part.w[i] = p;
			}
		for(i = 0; i < len; i++){
			bufc(b, '/');
			bufs(b, part.w[i]);
		}
		if(len == 0)
			bufc(b, '/');
		listfree(&part);
	}
	free(cwd);
}

/* an argument that begins or ends in blanks: they're no part of a condition */
static char*
trimmed(char *s, Node *n)
{
	char *e, *t;

	s = skipblank(s);
	for(e = s + strlen(s); e > s && blank(e[-1]); e--)
		;
	t = estrndup(s, e - s);
	s = expand(t, n);
	free(t);
	return s;
}

static void
fif(Buf *b, List *a, Node *n)
{
	char *c;
	int i;

	c = trimmed(a->w[0], n);
	i = *c != 0 ? 1 : 2;
	free(c);
	if(i < a->n)
		expandto(b, a->w[i], strlen(a->w[i]), n);
}

static void
for_(Buf *b, List *a, Node *n, int stop)
{
	char *c;
	int i;

	c = nil;
	for(i = 0; i < a->n; i++){
		free(c);
		c = trimmed(a->w[i], n);
		if((*c != 0) == stop)
			break;
	}
	if(c != nil && *c != 0)
		bufs(b, c);
	free(c);
}

static void
f_or(Buf *b, List *a, Node *n)
{
	for_(b, a, n, 1);
}

static void
f_and(Buf *b, List *a, Node *n)
{
	for_(b, a, n, 0);
}

static void
fforeach(Buf *b, List *a, Node *n)
{
	Var *v;
	char *name, *list, *s, *w;
	long len;
	int some;

	name = trimmed(a->w[0], n);
	list = expand(a->w[1], n);
	v = pushvar(name);
	some = 0;
	for(s = list; (w = nextword(&s, &len)) != nil;){
		free(v->val);
		v->val = estrndup(w, len);
		putword(b, &some, "", 0);
		expandto(b, a->w[2], strlen(a->w[2]), n);
	}
	popvar(v);
	free(name);
	free(list);
}

static void
fcall(Buf *b, List *a, Node *n)
{
	Frame f;
	Var *v;
	char *name;
	long len;

	name = skipblank(a->w[0]);
	for(len = strlen(name); len > 0 && blank(name[len-1]); len--)
		;
	if((v = findvar(name, len)) == nil)
		return;
	f = (Frame){frame, a};
	frame = &f;
	if(v->simple)
		bufs(b, v->val);
	else
		expandto(b, v->val, strlen(v->val), n);
	frame = f.up;
}

/* $(1), $(2)... in what's called, $(0) its name: 0 if the name isn't one of them */
int
callarg(Buf *b, char *name, long len)
{
	int i;

	if(frame == nil || len > 4)
		return 0;
	i = 0;
	for(; len > 0; len--, name++){
		if(*name < '0' || *name > '9')
			return 0;
		i = i*10 + *name - '0';
	}
	if(i < frame->arg->n)
		bufs(b, frame->arg->w[i]);
	return 1;
}

static void
fvalue(Buf *b, List *a, Node *n)
{
	Var *v;

	USED(n);
	if((v = findvar(a->w[0], strlen(a->w[0]))) != nil)
		bufs(b, v->val);
}

static void
f_error(Buf *b, List *a, Node *n)
{
	USED(b);
	USED(n);
	fatalat(here, "%s", a->w[0]);
}

static void
fwarning(Buf *b, List *a, Node *n)
{
	USED(b);
	USED(n);
	warn(here, "%s", a->w[0]);
}

static void
finfo(Buf *b, List *a, Node *n)
{
	USED(b);
	USED(n);
	oswrite(1, a->w[0], strlen(a->w[0]));
	oswrite(1, "\n", 1);
}

/* what the command prints, a blank for each newline and none at its end */
static void
fshell(Buf *b, List *a, Node *n)
{
	char *s, *e, *p;

	USED(n);
	s = osshell(a->w[0]);
	for(e = s + strlen(s); e > s && (e[-1] == '\n' || e[-1] == '\r'); e--)
		;
	*e = 0;
	for(p = s; *p != 0; p++)
		if(*p == '\n')
			*p = ' ';
	bufs(b, s);
	free(s);
}

static Func funcs[] = {
	{"abspath",	1, 1, 0, fabspath},
	{"addprefix",	2, 2, 0, faddprefix},
	{"addsuffix",	2, 2, 0, faddsuffix},
	{"and",		1, 0, 1, f_and},
	{"basename",	1, 1, 0, fbasename},
	{"call",	1, 0, 0, fcall},
	{"dir",		1, 1, 0, fdir},
	{"error",	1, 1, 0, f_error},
	{"filter",	2, 2, 0, ffilter},
	{"filter-out",	2, 2, 0, ffilterout},
	{"findstring",	2, 2, 0, ffindstring},
	{"firstword",	1, 1, 0, ffirstword},
	{"foreach",	3, 3, 1, fforeach},
	{"if",		2, 3, 1, fif},
	{"info",	1, 1, 0, finfo},
	{"join",	2, 2, 0, fjoin},
	{"lastword",	1, 1, 0, flastword},
	{"notdir",	1, 1, 0, fnotdir},
	{"or",		1, 0, 1, f_or},
	{"patsubst",	3, 3, 0, fpatsubst},
	{"shell",	1, 1, 0, fshell},
	{"sort",	1, 1, 0, fsort},
	{"strip",	1, 1, 0, fstrip},
	{"subst",	3, 3, 0, fsubst},
	{"suffix",	1, 1, 0, fsuffix},
	{"value",	1, 1, 0, fvalue},
	{"warning",	1, 1, 0, fwarning},
	{"wildcard",	1, 1, 0, fwildcard},
	{"word",	2, 2, 0, fword},
	{"wordlist",	3, 3, 0, fwordlist},
	{"words",	1, 1, 0, fwords},
};

/* the arguments, between commas that aren't inside brackets */
static void
split(List *l, char *s, char *e, int max)
{
	char *t;
	int n;

	n = 0;
	for(t = s; s < e; s++)
		if(*s == '(' || *s == '{')
			n++;
		else if(*s == ')' || *s == '}')
			n--;
		else if(*s == ',' && n <= 0 && (max == 0 || l->n < max - 1)){
			listadd(l, estrndup(t, s - t));
			t = s + 1;
		}
	listadd(l, estrndup(t, e - t));
}

int
function(Buf *b, char *s, long n, Node *scope)
{
	List a;
	Func *f;
	char *e, *t, *x;
	int i;

	e = s + n;
	for(t = s; t < e && ((*t >= 'a' && *t <= 'z') || *t == '-'); t++)
		;
	if(t == s || t == e || !blank(*t))
		return 0;
	for(f = funcs; f < funcs + sizeof funcs / sizeof funcs[0]; f++)
		if((long)strlen(f->name) == t - s && memcmp(f->name, s, t - s) == 0)
			break;
	if(f == funcs + sizeof funcs / sizeof funcs[0])
		fatalat(here, "there's no function %.*s here", (int)(t - s), s);
	while(t < e && blank(*t))
		t++;
	a = (List){nil, 0, 0};
	split(&a, t, e, f->max);
	if(a.n < f->min)
		fatalat(here, "$(%s) wants %d arguments", f->name, f->min);
	if(!f->lazy)
		for(i = 0; i < a.n; i++){
			x = expand(a.w[i], scope);
			free(a.w[i]);
			a.w[i] = x;
		}
	f->fn(b, &a, scope);
	listfree(&a);
	return 1;
}
