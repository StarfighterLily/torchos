/*
 * graph.c: what the goals depend on, whole, before anything is made: each
 * target's rule found (its own, or the pattern rule with the shortest $*
 * whose prerequisites are there or can be made), its prerequisites
 * visited in turn, and itself after them. order[] is then the order one
 * job at a time makes things in, GNU make's.
 */
#include <u.h>
#include <libc.h>
#include "make.h"

typedef struct Cand Cand;

enum {
	Nhash	= 4096,
	Maxchain = 5,		/* pattern rules one after another: .y to .c to .o */
};

/* a pattern rule that may be the target's */
struct Cand {
	Prule	*r;
	char	*stem;
	int	seq;
};

static Node	*nodes[Nhash];
Prule	*prules;
Node	**order;
int	norder;
static int	maxorder;

static int	findrule(Node*, int, int, Cand*, List*, List*);

static uint
hash(char *s)
{
	uint h;

	for(h = 5381; *s != 0; s++)
		h = h*33 ^ (uchar)*s;
	return h % Nhash;
}

Node*
findnode(char *name)
{
	Node *n;

	for(n = nodes[hash(name)]; n != nil; n = n->hash)
		if(strcmp(n->name, name) == 0)
			return n;
	return nil;
}

Node*
node(char *name)
{
	Node *n;
	uint h;

	if((n = findnode(name)) != nil)
		return n;
	n = emalloc(sizeof *n);
	n->name = estrdup(name);
	h = hash(name);
	n->hash = nodes[h];
	nodes[h] = n;
	return n;
}

File*
filestat(Node *n)
{
	if(!n->statted){
		n->statted = 1;
		if(osstat(n->name, &n->f) < 0)
			memset(&n->f, 0, sizeof n->f);
	}
	return &n->f;
}

/* is dep's file newer than n's? */
int
older(Node *n, Node *dep)
{
	return filestat(dep)->mtime > filestat(n)->mtime;
}

/* a later rule for the same patterns takes an earlier one's place, or its away if it has no recipe */
void
addprule(Prule *r)
{
	Prule **l, *q;
	int i;

	for(l = &prules; (q = *l) != nil;){
		if(q->target.n == r->target.n && strcmp(q->dep, r->dep) == 0){
			for(i = 0; i < r->target.n; i++)
				if(strcmp(q->target.w[i], r->target.w[i]) != 0)
					break;
			if(i == r->target.n){
				if(r->builtin)
					return;		/* these are read last */
				*l = q->next;
				continue;
			}
		}
		l = &q->next;
	}
	*l = r;
}

static void
putpart(Buf *b, char *s, int which)
{
	char *slash;

	slash = strrchr(s, '/');
	if(which == 'D')
		bufword(b, slash != nil ? s : ".", slash == nil || slash == s ? 1 : slash - s);
	else if(which == 'F')
		bufword(b, slash != nil ? slash + 1 : s, strlen(slash != nil ? slash + 1 : s));
	else
		bufword(b, s, strlen(s));
}

/* $@ $< $^ $+ $? $| $*, and each with D or F: its directories, its names in them */
int
autovar(Buf *out, char *name, long len, Node *n)
{
	Buf b;
	Node *d;
	int which, i, j;

	if(len < 1 || len > 2 || strchr("@<^+?|*%", name[0]) == nil)
		return 0;
	which = 0;
	if(len == 2){
		which = name[1];
		if(which != 'D' && which != 'F')
			return 0;
	}
	if(name[0] == '%')
		fatalat(here, "$%% isn't here: no archive's members");
	if(n == nil)
		return 1;
	b = (Buf){nil, 0, 0};
	switch(name[0]){
	case '@':
		putpart(&b, n->name, which);
		break;
	case '*':
		if(n->stem != nil)
			putpart(&b, n->stem, which);
		break;
	case '<':
		if(n->ndep > 0)
			putpart(&b, n->dep[0]->name, which);
		break;
	case '|':
		for(i = 0; i < n->norder; i++)
			putpart(&b, n->order[i]->name, which);
		break;
	default:
		for(i = 0; i < n->ndep; i++){
			d = n->dep[i];
			if(name[0] != '+'){
				for(j = 0; j < i && n->dep[j] != d; j++)
					;
				if(j < i)
					continue;
			}
			if(name[0] == '?' && !d->changed && filestat(n)->exists && !older(n, d))
				continue;
			putpart(&b, d->name, which);
		}
	}
	bufs(out, bufstr(&b));
	free(b.s);
	return 1;
}

/* can there be such a file, once what's to be made is? */
static int
canbe(char *name, int chain, int depth)
{
	List dep, ord;
	Cand c;
	Node *n;

	n = node(name);
	if(n->istarget || n->phony || n->mentioned || filestat(n)->exists)
		return 1;
	if(!chain || depth >= Maxchain)
		return 0;
	dep = ord = (List){nil, 0, 0};
	if(!findrule(n, chain, depth + 1, &c, &dep, &ord))
		return 0;
	free(c.stem);
	listfree(&dep);
	listfree(&ord);
	return 1;
}

/* the rule's prerequisites, for this target */
static void
ruledeps(Prule *r, Node *n, char *stem, char *dir, long ndir, List *dep, List *ord)
{
	Buf b;
	char *s, *w, *x, *t, *keep;
	long len;

	b = (Buf){nil, 0, 0};
	for(s = r->dep; (w = nextword(&s, &len)) != nil;){
		w = estrndup(w, len);
		x = psubst(w, stem, strlen(stem));
		if(b.n > 0)
			bufc(&b, ' ');
		if(ndir > 0 && strchr(w, '%') != nil)
			bufn(&b, dir, ndir);
		bufs(&b, x);
		free(w);
		free(x);
	}
	t = bufstr(&b);
	if(r->second){
		keep = n->stem;
		n->stem = stem;
		t = expand(b.s, n);
		n->stem = keep;
		free(b.s);
	}
	depwords(t, dep, ord);
	free(t);
}

static int
candcmp(const void *a, const void *b)
{
	const Cand *x, *y;
	long n;

	x = a;
	y = b;
	n = (long)strlen(x->stem) - (long)strlen(y->stem);
	return n != 0 ? (n < 0 ? -1 : 1) : x->seq - y->seq;
}

/* does the pattern make it? *stem is what its % is, *dir the directories it left out */
static int
makes(Prule *r, char *pat, char *name, char **stem, long *nstem, long *ndir)
{
	char *base;

	*ndir = 0;
	base = strrchr(name, '/');
	base = base != nil ? base + 1 : name;
	/* our own rule for a program is no rule for a header that's gone */
	if(r->builtin && strcmp(pat, "%") == 0 && strchr(base, '.') != nil)
		return 0;
	if(strchr(pat, '/') == nil){
		*ndir = base - name;
		name = base;
	}
	return pmatch(pat, name, strlen(name), stem, nstem) && *nstem > 0;
}

/*
 * The pattern rule for a target with no recipe of its own: 1 and the rule,
 * the stem and the prerequisites, or 0. chain: a prerequisite may be one
 * that a pattern rule makes.
 */
static int
findrule(Node *n, int chain, int depth, Cand *found, List *dep, List *ord)
{
	Cand *c;
	Prule *r;
	char *stem, *s;
	long nstem, ndir;
	int i, k, nc, max, ok;

	c = nil;
	nc = max = 0;
	for(r = prules; r != nil; r = r->next){
		if(r->busy || r->recipe == nil)
			continue;
		for(i = 0; i < r->target.n; i++){
			if(!makes(r, r->target.w[i], n->name, &stem, &nstem, &ndir))
				continue;
			if(nc == max){
				max = 2*max + 8;
				c = erealloc(c, max * sizeof c[0]);
			}
			c[nc] = (Cand){r, estrndup(stem, nstem), nc};
			nc++;
			break;
		}
	}
	if(nc > 1)
		qsort(c, nc, sizeof c[0], candcmp);
	ok = 0;
	for(k = 0; k < nc; k++){
		if(!ok){
			r = c[k].r;
			for(i = 0; !makes(r, r->target.w[i], n->name, &stem, &nstem, &ndir); i++)
				;
			r->busy = 1;
			ruledeps(r, n, c[k].stem, n->name, ndir, dep, ord);
			ok = 1;
			for(i = 0; ok && i < dep->n; i++)
				ok = canbe(dep->w[i], chain, depth);
			for(i = 0; ok && i < ord->n; i++)
				ok = canbe(ord->w[i], chain, depth);
			r->busy = 0;
			if(ok){
				*found = c[k];
				if(ndir > 0){
					s = emalloc(ndir + strlen(c[k].stem) + 1);
					memmove(s, n->name, ndir);
					strcpy(s + ndir, c[k].stem);
					free(c[k].stem);
					found->stem = s;
				}
				continue;
			}
			listfree(dep);
			listfree(ord);
		}
		free(c[k].stem);
	}
	free(c);
	return ok;
}

static void
adddeps(Node ***v, int *nv, List *l)
{
	int i;

	if(l->n == 0)
		return;
	*v = erealloc(*v, (*nv + l->n) * sizeof (*v)[0]);
	for(i = 0; i < l->n; i++)
		(*v)[(*nv)++] = node(l->w[i]);
	listfree(l);
}

/* the other targets a pattern rule with several makes at once */
static Group*
siblings(Node *n, Cand *c)
{
	Group *g;
	char *stem;
	long nstem, ndir;
	int i;

	g = emalloc(sizeof *g);
	ndir = 0;
	for(i = 0; i < c->r->target.n; i++)
		if(makes(c->r, c->r->target.w[i], n->name, &stem, &nstem, &ndir))
			break;
	stem = estrndup(stem, nstem);
	for(i = 0; i < c->r->target.n; i++){
		Buf b;
		char *s;

		b = (Buf){nil, 0, 0};
		bufn(&b, n->name, ndir);
		s = psubst(c->r->target.w[i], stem, nstem);
		bufs(&b, s);
		free(s);
		listadd(&g->name, b.s);
	}
	free(stem);
	return g;
}

/* everything the target depends on: its rules' prerequisites, and a pattern rule's first if it needs one */
static void
settle(Node *n)
{
	List dep, ord;
	Depset *d;
	Cand c;
	Node **v, *m;
	char *s;
	int i, nv, found;

	for(d = n->sets; d != nil; d = d->next)
		if(d->second != nil){
			if(d->stem != nil)
				n->stem = d->stem;
			here = n->pos;
			s = expand(d->second, n);
			depwords(s, &d->dep, &d->order);
			free(s);
		}
	if(n->recipe == nil && !n->phony){
		dep = ord = (List){nil, 0, 0};
		found = findrule(n, 0, 0, &c, &dep, &ord) || findrule(n, 1, 0, &c, &dep, &ord);
		if(found){
			n->recipe = c.r->recipe;
			n->stem = c.stem;
			adddeps(&n->dep, &n->ndep, &dep);
			adddeps(&n->order, &n->norder, &ord);
			if(c.r->target.n > 1){
				n->group = siblings(n, &c);
				for(i = 0; i < n->group->name.n; i++){
					m = node(n->group->name.w[i]);
					if(m != n && m->state == New && m->recipe == nil){
						m->recipe = n->recipe;
						m->group = n->group;
						m->stem = n->stem;
					}
				}
			}
		}
	}
	for(d = n->sets; d != nil; d = d->next){
		adddeps(&n->dep, &n->ndep, &d->dep);
		adddeps(&n->order, &n->norder, &d->order);
	}
	/* one of several made together waits for the one that makes them */
	if(n->group != nil){
		if(n->group->leader == nil)
			n->group->leader = n;
		else if(n->group->leader != n){
			n->recipe = nil;
			v = emalloc((n->ndep + 1) * sizeof v[0]);
			v[0] = n->group->leader;
			nv = 1;
			for(i = 0; i < n->ndep; i++)
				v[nv++] = n->dep[i];
			n->dep = v;
			n->ndep = nv;
		}
	}
}

void
visit(Node *n, Node *parent)
{
	Buf b;
	Node *p;
	int i;

	if(n->state == Visiting){
		b = (Buf){nil, 0, 0};
		bufs(&b, n->name);
		for(p = parent; p != nil && p != n; p = p->parent){
			bufs(&b, " <- ");
			bufs(&b, p->name);
		}
		fatalat(n->pos, "%s depends on itself: %s <- %s", n->name, b.s, n->name);
	}
	if(n->state != New)
		return;
	n->state = Visiting;
	n->parent = parent;
	settle(n);
	for(i = 0; i < n->ndep; i++)
		visit(n->dep[i], n);
	for(i = 0; i < n->norder; i++)
		visit(n->order[i], n);
	n->state = Waiting;
	if(norder == maxorder){
		maxorder = 2*maxorder + 256;
		order = erealloc(order, maxorder * sizeof order[0]);
	}
	order[norder++] = n;
}
