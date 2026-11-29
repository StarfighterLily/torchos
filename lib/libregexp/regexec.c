#include <u.h>
#include <libc.h>
#include "regexp.h"
#include "regimpl.h"

/*
 * Matching: every way the program could go is followed at once, a
 * thread each, in order of preference, so the time is the string's
 * length times the program's however tangled it is (Pike's method). Of
 * the matches that start leftmost it finds the one Flare's backtracking
 * would: the first way of each | and as many turns of each loop as let
 * the rest match. A turn of a loop that takes nothing isn't taken when
 * another has been, so a group in such a loop holds the turn before,
 * where backtracking leaves it the empty one, and (|a)+, whose first
 * choice is nothing, takes turns that backtracking wouldn't.
 */

typedef struct Thread Thread;
struct Thread {
	int	pc;
	const char	**sub;
};

typedef struct List List;
struct List {
	int	n;
	Thread	*t;
};

/* what add still has to do: go on at pc, or (pc < 0) put back a slot */
typedef struct Todo Todo;
struct Todo {
	int	pc;
	const char	*was;
};

typedef struct Match Match;
struct Match {
	Reprog	*prog;
	const char	*bol;
	const char	*eol;	/* nil: at a 0 */
	int	nslot;
	u32	gen;
	u32	*mark;		/* the pcs on the list being made */
	Todo	*todo;
	const char	**sub;	/* of the thread being added */
};

static int
atend(Match *m, const char *s)
{
	return m->eol != nil ? s == m->eol : *s == 0;
}

/* a thread at pc in l, or, as it's at a jump or a choice, threads where that leads, at s */
static void
add(Match *m, List *l, int pc, const char *s)
{
	Reinst *in;
	Thread *t;
	int ntodo;

	ntodo = 0;
	m->todo[ntodo++].pc = pc;
	while(ntodo > 0){
		pc = m->todo[--ntodo].pc;
		if(pc < 0){
			m->sub[-1-pc] = m->todo[ntodo].was;
			continue;
		}
		if(m->mark[pc] == m->gen)
			continue;
		m->mark[pc] = m->gen;
		in = &m->prog->inst[pc];
		switch(in->op){
		case Rjmp:
			m->todo[ntodo++].pc = pc + in->arg;
			break;
		case Rsplit:
			m->todo[ntodo++].pc = pc + in->n;
			m->todo[ntodo++].pc = pc + in->arg;
			break;
		case Rsave:
			if(in->arg < m->nslot){
				m->todo[ntodo].pc = -1 - in->arg;
				m->todo[ntodo++].was = m->sub[in->arg];
				m->sub[in->arg] = s;
			}
			m->todo[ntodo++].pc = pc + 1;
			break;
		case Rbol:
			if(s == m->bol || s[-1] == '\n')
				m->todo[ntodo++].pc = pc + 1;
			break;
		case Reol:
			if(atend(m, s) || *s == '\n')
				m->todo[ntodo++].pc = pc + 1;
			break;
		default:
			t = &l->t[l->n++];
			t->pc = pc;
			if(m->nslot != 0)
				memmove(t->sub, m->sub, m->nslot*sizeof m->sub[0]);
			break;
		}
	}
}

static int
inclass(Reprog *p, Reinst *in, Rune r)
{
	Range *g;

	g = &p->range[in->arg];
	for(int i = 0; i < in->n; i++)
		if(g[i].lo <= r && r <= g[i].hi)
			return 1;
	return 0;
}

static int
takes(Reprog *p, Reinst *in, Rune r)
{
	switch(in->op){
	case Rrune:
		return r == (Rune)in->arg;
	case Rany:
		return r != '\n';
	case Ranynl:
		return 1;
	case Rclass:
		return inclass(p, in, r);
	case Rnclass:
		return !inclass(p, in, r);
	}
	return 0;
}

/* the character at s, a byte that isn't UTF-8 counting as one */
static int
rune(Match *m, const char *s, Rune *r)
{
	if((*r = (uchar)*s) < Runeself)
		return 1;
	if(m->eol != nil && !fullrune(s, m->eol - s)){
		*r = Runeerror;
		return 1;
	}
	return chartorune(r, s);
}

int
regexec(Reprog *p, const char *str, Resub *mp, int ms)
{
	Match m;
	List l1, l2, *cl, *nl, *tl;
	Reinst *in;
	Rune r;
	const char *s, **subs, **best;
	char *mem;
	usize nsub, nthread;
	int matched, ntodo, n;

	m.prog = p;
	m.bol = str;
	m.eol = nil;
	s = str;
	if(mp == nil)
		ms = 0;
	if(ms > 0){
		if(mp[0].sp != nil)
			s = mp[0].sp;
		m.eol = mp[0].ep;
	}
	m.nslot = 2*(ms < p->nsub ? ms : p->nsub);

	/*
	 * Two lists, with slots for each thread, for the best match and to
	 * work in; what add has to do (each pc is gone on from once and
	 * leaves two things at most); the marks.
	 */
	nthread = 2*(usize)p->ninst;
	nsub = (nthread + 2)*m.nslot;
	ntodo = 2*p->ninst + 1;
	mem = mallocz(nsub*sizeof subs[0] + nthread*sizeof(Thread) + ntodo*sizeof(Todo) + p->ninst*sizeof(u32), 1);
	if(mem == nil)
		return -1;
	subs = (const char**)mem;
	l1.t = (Thread*)(subs + nsub);
	l2.t = l1.t + p->ninst;
	m.todo = (Todo*)(l1.t + nthread);
	m.mark = (u32*)(m.todo + ntodo);
	for(usize i = 0; i < nthread; i++)
		l1.t[i].sub = subs + i*m.nslot;
	m.sub = subs + nthread*m.nslot;
	best = m.sub + m.nslot;

	cl = &l1;
	nl = &l2;
	cl->n = 0;
	m.gen = 1;
	matched = 0;
	for(;;){
		if(!matched){
			if(cl->n == 0 && p->first >= 0)
				while(!atend(&m, s) && (uchar)*s != p->first)
					s++;
			/* a match could start here too, if nothing comes of those that started before */
			for(int i = 0; i < m.nslot; i++)
				m.sub[i] = nil;
			add(&m, cl, 0, s);
		}
		if(cl->n == 0 && matched)
			break;
		n = atend(&m, s) ? 0 : rune(&m, s, &r);
		nl->n = 0;
		m.gen++;
		for(int i = 0; i < cl->n; i++){
			in = &p->inst[cl->t[i].pc];
			if(in->op == Rmatch){
				/* better than any after it on the list */
				matched = 1;
				if(m.nslot != 0)
					memmove(best, cl->t[i].sub, m.nslot*sizeof best[0]);
				break;
			}
			if(n != 0 && takes(p, in, r)){
				if(m.nslot != 0)
					memmove(m.sub, cl->t[i].sub, m.nslot*sizeof m.sub[0]);
				add(&m, nl, cl->t[i].pc + 1, s + n);
			}
		}
		if(n == 0 || (matched && m.nslot == 0))
			break;
		s += n;
		tl = cl;
		cl = nl;
		nl = tl;
	}
	if(matched)
		for(int i = 0; i < ms; i++){
			mp[i].sp = mp[i].ep = nil;
			if(2*i < m.nslot && best[2*i] != nil && best[2*i+1] != nil){
				mp[i].sp = (char*)best[2*i];
				mp[i].ep = (char*)best[2*i+1];
			}
		}
	free(mem);
	return matched;
}
