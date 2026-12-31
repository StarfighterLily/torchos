/*
 * read.c: makefiles read: their lines joined, conditionals followed,
 * variables set, and rules given to graph.c. What GNU make has and this
 * doesn't is an error here, with its line.
 */
#include <u.h>
#include <libc.h>
#include "make.h"

typedef struct Cond Cond;
typedef struct In In;
typedef struct Pend Pend;

struct In {
	char	*p;		/* the next line */
	char	*e;
	Pos	pos;		/* its number */
	int	builtin;
};

/* an ifeq or the like that hasn't had its endif */
struct Cond {
	Cond	*up;
	Pos	pos;
	int	on;		/* its lines are read now */
	int	was;		/* they have been, or are never to be: no else's are */
	int	last;		/* the plain else has been */
};

/* a rule, whose recipe may be the lines that follow */
struct Pend {
	int	on;
	List	target;
	char	*pat;		/* a static pattern rule's target pattern */
	char	*dep;
	Recipe	*recipe;	/* nil if it has none, which isn't an empty one */
	int	grouped;
	int	second;
	int	builtin;
	Pos	pos;
};

enum { Maxinclude = 30 };

static Pend	pend;
static Cond	*cond;
static int	secondexp;	/* .SECONDEXPANSION has been read */
static int	nobuiltin;	/* .SUFFIXES: with nothing after it */
static int	ninclude;
char	*firstgoal;

static void	parse(In*);

static int
isword(char *s, char *w)
{
	int n;

	n = strlen(w);
	return strncmp(s, w, n) == 0 && (s[n] == 0 || blank(s[n]));
}

static void
trimend(char *s)
{
	char *e;

	for(e = s + strlen(s); e > s && blank(e[-1]); e--)
		;
	*e = 0;
}

/* a line as it is in the file, without its newline */
static char*
physical(In *in, long *n)
{
	char *s, *e;

	s = in->p;
	for(e = s; e < in->e && *e != '\n'; e++)
		;
	in->p = e < in->e ? e + 1 : e;
	in->pos.line++;
	if(e > s && e[-1] == '\r')
		e--;
	*n = e - s;
	return s;
}

/* does the line go on? An odd number of backslashes at its end says so */
static int
goeson(In *in, char *s, long n)
{
	long i;

	for(i = n; i > 0 && s[i-1] == '\\'; i--)
		;
	return (n - i) % 2 == 1 && in->p < in->e;
}

/* a recipe's line, and those it goes on to, joined: rc has no \ at a line's end */
static char*
recipeline(In *in)
{
	Buf b;
	char *s;
	long n;
	int more;

	b = (Buf){nil, 0, 0};
	do{
		s = physical(in, &n);
		if(n > 0 && *s == '\t'){
			s++;
			n--;
		}
		more = goeson(in, s, n);
		bufn(&b, s, more ? n-1 : n);
	}while(more);
	return bufstr(&b);
}

/* any other line: joined with one blank for each \, and its comment gone */
static char*
logical(In *in)
{
	Buf b;
	char *s, *t, *p;
	long n;
	int more;

	b = (Buf){nil, 0, 0};
	do{
		s = physical(in, &n);
		more = goeson(in, s, n);
		if(more)
			n--;
		if(b.n > 0)
			while(n > 0 && blank(*s)){
				s++;
				n--;
			}
		if(more)
			while(n > 0 && blank(s[n-1]))
				n--;
		bufn(&b, s, n);
		if(more)
			bufc(&b, ' ');
	}while(more);
	for(p = t = bufstr(&b); *p != 0 && *p != '#'; p++){
		if(p[0] == '\\' && p[1] == '#')
			p++;
		*t++ = *p;
	}
	*t = 0;
	return b.s;
}

/*
 * NAME = value, and which: '=', ':' (:= and ::=), '?', '+'; 0 if it isn't
 * one. The line is cut up: *name and *val are in it.
 */
static int
assignment(char *s, char **name, char **val)
{
	char *p, *e;
	int op;

	s = skipblank(s);
	for(p = s; ; p++){
		if(*p == 0)
			return 0;
		if(*p == '$'){
			p = skipref(p);
			if(*p == 0)
				return 0;
			continue;
		}
		if(*p == '=')
			break;
		if(*p == ':'){
			if(p[1] == '=' || (p[1] == ':' && p[2] == '='))
				break;
			return 0;
		}
	}
	e = p;
	op = *p;
	if(op == ':')
		p += p[1] == '=' ? 1 : 2;
	else if(p > s && (p[-1] == '?' || p[-1] == '+' || p[-1] == '!')){
		op = p[-1];
		e--;
	}
	while(e > s && blank(e[-1]))
		e--;
	for(char *q = s; q < e; q++){
		if(*q == '$')
			q = skipref(q);
		else if(blank(*q))
			return 0;
	}
	if(op == '!')
		fatalat(here, "!= isn't here: use $(shell)");
	*e = 0;
	*name = s;
	*val = skipblank(p + 1);
	return op;
}

/* the prerequisites in text: those after a | are the order's alone */
void
depwords(char *s, List *dep, List *ord)
{
	List *l;
	char *w, *x;
	long n;
	int i;

	l = dep;
	while((w = nextword(&s, &n)) != nil){
		if(n == 1 && *w == '|'){
			l = ord;
			continue;
		}
		while(n > 2 && w[0] == '.' && w[1] == '/'){
			w += 2;
			n -= 2;
		}
		x = estrndup(w, n);
		if(!isglob(x)){
			listadd(l, x);
			continue;
		}
		i = l->n;
		glob(l, x);
		if(l->n == i)
			listadd(l, x);	/* a pattern that matches nothing is itself */
		else
			free(x);
	}
}

static void
special(char *t, List *dep)
{
	int i;

	if(strcmp(t, ".PHONY") == 0)
		for(i = 0; i < dep->n; i++)
			node(dep->w[i])->phony = node(dep->w[i])->mentioned = 1;
	else if(strcmp(t, ".PRECIOUS") == 0)
		for(i = 0; i < dep->n; i++)
			node(dep->w[i])->precious = 1;
	else if(strcmp(t, ".SECONDEXPANSION") == 0)
		secondexp = 1;
	else if(strcmp(t, ".SILENT") == 0 && dep->n == 0)
		sflag = 1;
	else if(strcmp(t, ".NOTPARALLEL") == 0)
		njobs = 1;
	else if(strcmp(t, ".SUFFIXES") == 0){
		if(dep->n == 0)
			nobuiltin = 1;
	}else if(strcmp(t, ".SECONDARY") != 0 && strcmp(t, ".INTERMEDIATE") != 0 && strcmp(t, ".DELETE_ON_ERROR") != 0)
		fatalat(pend.pos, "%s isn't here", t);
}

/* .c.o, the old way to write %.o: %.c: a new pattern and what it's from, or 0 */
static int
suffixrule(char *t, char **pat, char **from)
{
	char *dot, *s;

	if(t[0] != '.' || (dot = strchr(t + 1, '.')) == nil || strchr(dot + 1, '.') != nil)
		return 0;
	for(s = t; *s != 0; s++)
		if(*s != '.' && (*s < 'a' || *s > 'z') && (*s < 'A' || *s > 'Z') && (*s < '0' || *s > '9'))
			return 0;
	if(dot == t + 1 || dot[1] == 0)
		return 0;
	*pat = smprint("%%%s", dot);
	*from = smprint("%%%.*s", (int)(dot - t), t);
	if(*pat == nil || *from == nil)
		fatal("out of memory");
	return 1;
}

static void
patternrule(List target, char *dep)
{
	Prule *r;

	r = emalloc(sizeof *r);
	r->target = target;
	r->dep = dep;
	r->recipe = pend.recipe;
	r->second = pend.second;
	r->builtin = pend.builtin;
	addprule(r);
}

static void
explicit(char *t, char *stem, long nstem, Group *g)
{
	Depset *d, **l;
	Node *n;
	char *text;
	int i;

	n = node(t);
	n->istarget = n->mentioned = 1;
	if(pend.pat != nil){
		Buf b;
		char *s, *w, *x;
		long len;

		/* each word's own % */
		b = (Buf){nil, 0, 0};
		for(s = pend.dep; (w = nextword(&s, &len)) != nil;){
			w = estrndup(w, len);
			x = psubst(w, stem, nstem);
			bufword(&b, x, strlen(x));
			free(w);
			free(x);
		}
		text = bufstr(&b);
	}else
		text = estrdup(pend.dep);
	d = emalloc(sizeof *d);
	if(pend.pat != nil)
		d->stem = estrndup(stem, nstem);
	if(pend.second && strchr(text, '$') != nil)
		d->second = text;
	else{
		depwords(text, &d->dep, &d->order);
		free(text);
	}
	for(i = 0; i < d->dep.n; i++)
		node(d->dep.w[i])->mentioned = 1;
	for(i = 0; i < d->order.n; i++)
		node(d->order.w[i])->mentioned = 1;
	if(pend.recipe != nil){
		if(n->recipe != nil)
			fatalat(pend.pos, "%s has a recipe already, at %s:%d", t, n->recipe->pos.file, n->recipe->pos.line);
		n->recipe = pend.recipe;
		n->group = g;
		n->pos = pend.pos;
		if(d->stem != nil)
			n->stem = d->stem;
		d->next = n->sets;	/* $< is the first of the rule that has the recipe */
		n->sets = d;
		return;
	}
	if(n->pos.file == nil)
		n->pos = pend.pos;
	for(l = &n->sets; *l != nil; l = &(*l)->next)
		;
	*l = d;
}

/* the rule being read is whole */
static void
flush(void)
{
	Group *g;
	List dep, ord, one;
	char *t, *stem, *pat, *from;
	long nstem;
	int i, npat;

	if(!pend.on)
		return;
	pend.on = 0;
	npat = 0;
	for(i = 0; i < pend.target.n; i++)
		if(strchr(pend.target.w[i], '%') != nil)
			npat++;
	if(npat > 0 && pend.pat == nil){
		if(npat != pend.target.n)
			fatalat(pend.pos, "a rule for a pattern and for a name");
		patternrule(pend.target, pend.dep);
		return;
	}
	g = nil;
	if(pend.grouped){
		if(pend.recipe == nil)
			fatalat(pend.pos, "&: and no recipe");
		g = emalloc(sizeof *g);
		for(i = 0; i < pend.target.n; i++)
			listadd(&g->name, pend.target.w[i]);
	}
	for(i = 0; i < pend.target.n; i++){
		t = pend.target.w[i];
		stem = "";
		nstem = 0;
		if(strchr(t, '(') != nil)
			fatalat(pend.pos, "%s: an archive's members can't be targets", t);
		if(pend.pat != nil && !pmatch(pend.pat, t, strlen(t), &stem, &nstem))
			fatalat(pend.pos, "%s doesn't match %s", t, pend.pat);
		if(suffixrule(t, &pat, &from)){
			one = (List){nil, 0, 0};
			listadd(&one, pat);
			patternrule(one, from);
			continue;
		}
		if(t[0] == '.' && strchr(t, '/') == nil && t[1] >= 'A' && t[1] <= 'Z'){
			dep = ord = (List){nil, 0, 0};
			depwords(pend.dep, &dep, &ord);
			special(t, &dep);
			listfree(&dep);
			listfree(&ord);
			continue;
		}
		if(firstgoal == nil && t[0] != '.')
			firstgoal = t;
		explicit(t, stem, nstem, g);
	}
	free(pend.dep);
}

static void
addline(char *s)
{
	Recipe *r;

	if(pend.recipe == nil){
		pend.recipe = emalloc(sizeof *pend.recipe);
		pend.recipe->pos = here;
	}
	r = pend.recipe;
	if(r->n == r->max){
		r->max = 2*r->max + 2;
		r->line = erealloc(r->line, r->max * sizeof r->line[0]);
	}
	r->line[r->n++] = s;
}

/* the first of c in s that isn't inside a $( ) */
static char*
outside(char *s, int c)
{
	for(; *s != 0; s++){
		if(*s == c)
			return s;
		if(*s == '$'){
			s = skipref(s);
			if(*s == 0)
				break;
		}
	}
	return nil;
}

static void
rule(In *in, char *s)
{
	List target, junk;
	char *colon, *semi, *rest, *t, *name, *val, *w;
	int op, i, grouped;

	if((colon = outside(s, ':')) == nil){
		/* the colon may be in a variable */
		w = expand(s, nil);
		if((colon = strchr(w, ':')) == nil){
			if(*skipblank(w) == 0){
				free(w);
				return;		/* $(info), or a variable with nothing in it */
			}
			fatalat(here, "this isn't a rule or a variable: %.60s", skipblank(s));
		}
		s = w;
	}
	if(colon[1] == ':')
		fatalat(here, ":: rules aren't here");
	grouped = colon > s && colon[-1] == '&';
	colon[-grouped] = 0;
	rest = colon + 1;
	t = expand(s, nil);
	target = junk = (List){nil, 0, 0};
	depwords(t, &target, &junk);
	free(t);
	if(junk.n > 0)
		fatalat(here, "a | before the colon");
	if(target.n == 0)
		return;
	t = estrdup(rest);
	semi = outside(rest, ';');
	w = outside(rest, '=');
	if((semi == nil || (w != nil && w < semi)) && (op = assignment(t, &name, &val)) != 0){
		name = expand(name, nil);
		for(i = 0; i < target.n; i++){
			if(strchr(target.w[i], '%') != nil)
				fatalat(here, "a pattern can't have variables of its own here");
			settarget(node(target.w[i]), name, val, op);
		}
		free(name);
		free(t);
		listfree(&target);
		return;
	}
	free(t);
	memset(&pend, 0, sizeof pend);
	pend.on = 1;
	pend.target = target;
	pend.grouped = grouped;
	pend.second = secondexp;
	pend.builtin = in->builtin;
	pend.pos = here;
	if(semi != nil){
		*semi++ = 0;
		addline(estrdup(skipblank(semi)));
	}
	if((colon = outside(rest, ':')) != nil){
		*colon = 0;
		pend.pat = expand(rest, nil);
		trimend(pend.pat);
		pend.pat = skipblank(pend.pat);
		if(strchr(pend.pat, '%') == nil)
			fatalat(here, "a static rule's pattern has no %%: %s", pend.pat);
		rest = colon + 1;
		if(outside(rest, ':') != nil)
			fatalat(here, "too many colons");
	}
	pend.dep = expand(rest, nil);
}

/* ifeq's two: (a,b), or 'a' "b" */
static int
equal(char *s)
{
	char *a, *b, *p;
	int c, n, r;

	s = skipblank(s);
	trimend(s);
	if(*s == '('){
		for(p = ++s, n = 0; *p != 0 && (*p != ',' || n > 0); p++)
			if(*p == '(')
				n++;
			else if(*p == ')')
				n--;
		if(*p == 0 || p[strlen(p)-1] != ')')
			fatalat(here, "ifeq wants (a,b)");
		*p++ = 0;
		p[strlen(p)-1] = 0;
		trimend(s);
		a = expand(s, nil);
		b = expand(skipblank(p), nil);
	}else{
		c = *s;
		if((c != '\'' && c != '"') || (p = strchr(s + 1, c)) == nil)
			fatalat(here, "ifeq wants (a,b)");
		*p++ = 0;
		a = expand(s + 1, nil);
		p = skipblank(p);
		c = *p;
		if((c != '\'' && c != '"') || (s = strchr(p + 1, c)) == nil || *skipblank(s + 1) != 0)
			fatalat(here, "ifeq wants two");
		*s = 0;
		b = expand(p + 1, nil);
	}
	r = strcmp(a, b) == 0;
	free(a);
	free(b);
	return r;
}

/* is it an if of some kind, and does it hold? -1 if it isn't one. Only asked if it matters */
static int
test(char *s, int ask)
{
	char *name;
	Var *v;
	int not, r;

	not = isword(s, "ifneq") || isword(s, "ifndef");
	if(isword(s, "ifeq") || strncmp(s, "ifeq(", 5) == 0)
		return !ask || equal(s + 4);
	if(isword(s, "ifneq") || strncmp(s, "ifneq(", 6) == 0)
		return !ask || !equal(s + 5);
	if(!isword(s, "ifdef") && !isword(s, "ifndef"))
		return -1;
	if(!ask)
		return 1;
	name = expand(skipblank(s + 5 + not), nil);
	trimend(name);
	v = findvar(name, strlen(name));
	r = v != nil && v->val[0] != 0;
	free(name);
	return r != not;
}

/* ifeq, else, endif: 1 if the line was one */
static int
conditional(char *s)
{
	Cond *c;
	int r, on;

	on = cond == nil || cond->on;
	if((r = test(s, on)) >= 0){
		c = emalloc(sizeof *c);
		c->up = cond;
		c->pos = here;
		c->on = on && r;
		c->was = !on || r;
		cond = c;
		return 1;
	}
	if(isword(s, "else")){
		if((c = cond) == nil || c->last)
			fatalat(here, "else with no if");
		s = skipblank(s + 4);
		if(*s == 0){
			c->last = 1;
			c->on = !c->was;
		}else{
			if((r = test(s, !c->was)) < 0)
				fatalat(here, "else, and then what? %s", s);
			c->on = !c->was && r;
		}
		c->was |= c->on;
		return 1;
	}
	if(isword(s, "endif")){
		if((c = cond) == nil)
			fatalat(here, "endif with no if");
		cond = c->up;
		free(c);
		return 1;
	}
	return 0;
}

static void
include(char *s, int must)
{
	List l, junk;
	Pos p;
	char *t;
	int i;

	t = expand(s, nil);
	l = junk = (List){nil, 0, 0};
	depwords(t, &l, &junk);
	free(t);
	p = here;
	for(i = 0; i < l.n; i++){
		readmakefile(l.w[i], must);
		here = p;
	}
	listfree(&l);
	listfree(&junk);
}

static void
doexport(char *s)
{
	char *name, *val, *w, *t;
	long n;
	int op;

	s = skipblank(s);
	if(*s == 0){
		autoexport = 1;
		return;
	}
	if((op = assignment(s, &name, &val)) != 0){
		name = expand(name, nil);
		setvar(name, val, op, Ofile);
		exportvar(name);
		free(name);
		return;
	}
	t = s = expand(s, nil);
	while((w = nextword(&s, &n)) != nil){
		w = estrndup(w, n);
		exportvar(w);
		free(w);
	}
	free(t);
}

static char *nothere[] = {"define", "endef", "undefine", "override", "private", "unexport", "vpath", "load", "-load"};

static void
line(In *in, char *text)
{
	char *s, *name, *val;
	int op;
	uint i;

	s = skipblank(text);
	if(*s == 0)
		return;
	flush();
	if((op = assignment(s, &name, &val)) != 0){
		name = expand(name, nil);
		setvar(name, val, op, in->builtin ? Odefault : Ofile);
		free(name);
	}else if(isword(s, "include"))
		include(s + 7, 1);
	else if(isword(s, "-include") || isword(s, "sinclude"))
		include(s + 8, 0);
	else if(isword(s, "export"))
		doexport(s + 6);
	else{
		for(i = 0; i < sizeof nothere / sizeof nothere[0]; i++)
			if(isword(s, nothere[i]) && outside(s, ':') == nil)
				fatalat(here, "%s isn't here", nothere[i]);
		rule(in, s);
	}
}

static void
parse(In *in)
{
	Cond *top;
	char *s;

	top = cond;
	while(in->p < in->e){
		here = in->pos;
		here.line++;
		if(*in->p == '\t'){
			s = recipeline(in);
			if(cond != nil && !cond->on)
				;
			else if(pend.on){
				addline(s);
				continue;
			}else if(*skipblank(s) != 0 && *skipblank(s) != '#')
				fatalat(here, "a recipe's line, and no rule before it");
			free(s);
			continue;
		}
		s = logical(in);
		if(!conditional(skipblank(s)) && (cond == nil || cond->on))
			line(in, s);
		free(s);
	}
	flush();
	if(cond != top)
		fatalat(cond->pos, "an if with no endif");
}

void
readtext(char *name, char *text, int builtin)
{
	In in;

	if(builtin && nobuiltin)
		return;
	in = (In){text, text + strlen(text), {name, 0}, builtin};
	parse(&in);
}

void
readmakefile(char *name, int must)
{
	In in;
	char *s;
	long n;

	if((s = osread(name, &n)) == nil){
		if(must)
			fatalat(here, "can't read %s: %r", name);
		return;
	}
	if(++ninclude > Maxinclude)
		fatalat(here, "makefiles that include each other");
	in = (In){s, s + n, {estrdup(name), 0}, 0};
	parse(&in);
	ninclude--;
	free(s);
}
