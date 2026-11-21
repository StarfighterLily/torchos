#include "rc.h"

/*
 * word.c: what words become. Every value is a list of strings.
 * Concatenation (a^b, or two words with nothing between) joins lists
 * pairwise if they're the same length, or one string to each of a list;
 * anything else is an error, as an empty list is. Patterns are expanded
 * last (eval): text that came from a variable or a command is never a
 * pattern, since only literal unquoted * ? [ carry GLOB marks.
 */

Word*
newword(const char *s, Word *next)
{
	Word *w;

	w = talloc(sizeof *w);
	w->s = tstrdup(s);
	w->next = next;
	return w;
}

int
count(Word *w)
{
	int n;

	for(n = 0; w != nil; w = w->next)
		n++;
	return n;
}

char*
flatten(Word *w, char *sep)
{
	usize n, ls;
	Word *x;
	char *s, *p;

	ls = strlen(sep);
	n = 1;
	for(x = w; x != nil; x = x->next)
		n += strlen(x->s) + ls;
	p = s = talloc(n);
	for(x = w; x != nil; x = x->next){
		if(x != w){
			strcpy(p, sep);
			p += ls;
		}
		strcpy(p, x->s);
		p += strlen(p);
	}
	*p = 0;
	return s;
}

Word*
copywords(Word *w)
{
	Word *head, **tail, *c;

	head = nil;
	tail = &head;
	for(; w != nil; w = w->next){
		c = emalloc(sizeof *c);
		c->s = estrdup(w->s);
		*tail = c;
		tail = &c->next;
	}
	return head;
}

void
freewords(Word *w)
{
	Word *next;

	for(; w != nil; w = next){
		next = w->next;
		free(w->s);
		free(w);
	}
}

/* in the arena: a list's copy, so what a variable holds can change under it */
static Word*
tcopy(Word *w)
{
	Word *head, **tail;

	head = nil;
	tail = &head;
	for(; w != nil; w = w->next){
		*tail = newword(w->s, nil);
		tail = &(*tail)->next;
	}
	return head;
}

char*
unglob(const char *s)
{
	char *d, *p;

	p = d = talloc(strlen(s) + 1);
	for(; *s != 0; s++)
		if(*s != GLOB)
			*p++ = *s;
	*p = 0;
	return d;
}

static int
hasglob(const char *s)
{
	return strchr(s, GLOB) != nil;
}

static Word *evalw(Node*);

/* a variable's name: one word, from text or from $indirection */
static char*
varname(Node *n)
{
	Word *w;

	w = evalw(n);
	if(count(w) != 1)
		rcerror("variable name not singleton");
	return unglob(w->s);
}

static Word*
joined(char *a, char *b)
{
	Word *w;

	w = talloc(sizeof *w);
	w->s = talloc(strlen(a) + strlen(b) + 1);
	strcpy(w->s, a);
	strcat(w->s, b);
	return w;
}

static Word*
concat(Word *l, Word *r)
{
	Word *head, **tail, *x, *y;
	int nl, nr;

	nl = count(l);
	nr = count(r);
	if(nl == 0 || nr == 0)
		rcerror("null list in concatenation");
	if(nl != 1 && nr != 1 && nl != nr)
		rcerror("mismatched list lengths in concatenation");
	head = nil;
	tail = &head;
	/* a single string on either side goes with each of the other's; else they pair */
	for(x = l, y = r; x != nil && y != nil; ){
		*tail = joined(x->s, y->s);
		tail = &(*tail)->next;
		if(nl != 1)
			x = x->next;
		if(nr != 1)
			y = y->next;
		if(nl == 1 && nr == 1)
			break;
	}
	return head;
}

/* $a(subs): each subscript n, n-m or n- (from 1) */
static Word*
subscript(Word *val, Word *subs)
{
	Word *head, **tail, *x;
	char *p;
	int lo, hi, i, n;

	head = nil;
	tail = &head;
	n = count(val);
	for(; subs != nil; subs = subs->next){
		lo = strtol(subs->s, &p, 10);
		hi = lo;
		if(*p == '-'){
			p++;
			hi = *p == 0 ? n : strtol(p, &p, 10);
		}
		if(*p != 0 || lo < 1)
			rcerror("bad subscript %s", subs->s);
		for(i = 1, x = val; x != nil && i <= hi; i++, x = x->next)
			if(i >= lo){
				*tail = newword(x->s, nil);
				tail = &(*tail)->next;
			}
	}
	return head;
}

/* `{body}: its output split at the characters of $ifs */
static Word*
backquote(Node *body)
{
	Word *head, **tail, *ifsw;
	char *buf, *nb, *ifs, *p, *start;
	long n, have, cap;
	int fd[2], pid;

	if(pipe(fd) < 0)
		rcerror("pipe: %r");
	if((pid = dofork(0)) == 0){
		close(fd[0]);
		dup(fd[1], 1);
		close(fd[1]);
		runlast(body);
	}
	close(fd[1]);
	cap = 1024;
	have = 0;
	buf = emalloc(cap + 1);
	for(;;){
		if(have == cap){
			if((nb = realloc(buf, 2*cap + 1)) == nil)
				break;
			buf = nb;
			cap *= 2;
		}
		n = read(fd[0], buf + have, cap - have);
		if(n <= 0)
			break;
		have += n;
	}
	close(fd[0]);
	buf[have] = 0;
	waitfor(pid);
	ifsw = getvar("ifs");
	ifs = ifsw != nil ? flatten(ifsw, "") : " \t\n";
	head = nil;
	tail = &head;
	for(p = buf; *p != 0; ){
		while(*p != 0 && strchr(ifs, *p) != nil)
			p++;
		if(*p == 0)
			break;
		start = p;
		while(*p != 0 && strchr(ifs, *p) == nil)
			p++;
		n = p - start;
		*tail = talloc(sizeof **tail);
		(*tail)->s = talloc(n + 1);
		memmove((*tail)->s, start, n);
		tail = &(*tail)->next;
	}
	free(buf);
	return head;
}

/* a word's value with its GLOB marks still in */
static Word*
evalw(Node *n)
{
	Word *head, **tail, *w;
	char buf[24];

	switch(n->type){
	case Nword:
		return newword(n->s, nil);
	case Ndollar:
		return tcopy(getvar(varname(n->a)));
	case Ncount:
		snprint(buf, sizeof buf, "%d", count(getvar(varname(n->a))));
		return newword(buf, nil);
	case Nflat:
		return newword(flatten(getvar(varname(n->a)), " "), nil);
	case Nsub:
		return subscript(getvar(varname(n->a)), evallist(n->b));
	case Nconcat:
		return concat(evalw(n->a), evalw(n->b));
	case Nbq:
		return backquote(n->a);
	case Nlist:
		head = nil;
		tail = &head;
		for(n = n->a; n != nil; n = n->next){
			*tail = evalw(n);
			for(w = *tail; w != nil; w = w->next)
				tail = &w->next;
		}
		return head;
	}
	rcerror("can't evaluate a node of type %d", n->type);
}

Word*
evalnoglob(Node *n)
{
	return evalw(n);
}

Word*
eval(Node *n)
{
	Word *head, **tail, *w;

	head = nil;
	tail = &head;
	for(w = evalw(n); w != nil; w = w->next){
		if(hasglob(w->s))
			*tail = glob(w->s, nil);
		else
			*tail = newword(w->s, nil);
		while(*tail != nil)
			tail = &(*tail)->next;
	}
	return head;
}

Word*
evallist(Node *n)
{
	Word *head, **tail;

	head = nil;
	tail = &head;
	for(; n != nil; n = n->next){
		*tail = eval(n);
		while(*tail != nil)
			tail = &(*tail)->next;
	}
	return head;
}
