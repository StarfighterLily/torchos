/*
 * run.c: what's out of date is made. Targets are taken in graph.c's order,
 * each when everything it depends on is done, and up to njobs recipes run
 * at once, each a line at a time.
 */
#include <u.h>
#include <libc.h>
#include "make.h"

typedef struct Job Job;
struct Job {
	Node	*n;
	char	**line;		/* expanded, each with its @ - + still before it */
	uchar	*always;	/* the line names $(MAKE): run even for -n */
	int	nline;
	int	i;		/* the line that's running, or is next */
	int	pid;
	int	ignore;		/* the line's -: how it ends doesn't matter */
	File	before;		/* the target, as it was */
};

static Job	*jobs;
static int	nrunning;
static int	nfailed;
static int	stopping;	/* nothing more is to be started */

/* rc's status for a pipeline is each command's, with a | between: a|b| all empty is success */
static int
success(char *s)
{
	while(*s == '|')
		s++;
	return *s == 0;
}

static int
samefile(File *a, File *b)
{
	return a->exists == b->exists && a->mtime == b->mtime && a->path == b->path && a->vers == b->vers;
}

static void
say(int fd, char *s)
{
	oswrite(fd, s, strlen(s));
	oswrite(fd, "\n", 1);
}

/* the target is made, or there was no making to do. changed: what depends on it is out of date */
static void
done(Node *n, int changed)
{
	n->state = Done;
	n->changed = changed;
	if(changed && (nflag || n->phony || !filestat(n)->exists || n->recipe == nil)){
		n->statted = 1;
		n->f.mtime = Forever;
	}
}

static void
fail(Node *n, char *why)
{
	n->failed = 1;
	n->state = Done;
	nfailed++;
	if(why != nil)
		fprint(2, "make: %s: %s\n", n->name, why);
	if(!kflag)
		stopping = 1;
}

/* the recipe has run to its end: what of its targets? */
static void
finish(Job *j)
{
	File f;
	Node *n;
	int i;

	n = j->n;
	n->ran = 1;
	n->statted = 0;
	if(n->group != nil)
		for(i = 0; i < n->group->name.n; i++)
			node(n->group->name.w[i])->statted = 0;
	if(nflag)
		done(n, 1);
	else{
		f = *filestat(n);
		done(n, !f.exists || !samefile(&f, &j->before));
	}
	j->n = nil;
	free(j->line);
	free(j->always);
	nrunning--;
}

/* half a file is worse than none: it would be newer than what it's made from */
static void
cleanup(Job *j)
{
	File f;
	Group *g;
	Node *n;
	int i;

	n = j->n;
	g = n->group;
	for(i = 0; i < (g != nil ? g->name.n : 1); i++){
		if(g != nil)
			n = node(g->name.w[i]);
		if(n->phony || n->precious || osstat(n->name, &f) < 0 || !f.exists)
			continue;
		if(n == j->n && samefile(&f, &j->before))
			continue;
		if(n != j->n && n->statted && samefile(&f, &n->f))
			continue;
		if(osremove(n->name) == 0)
			fprint(2, "make: %s removed\n", n->name);
	}
}

/* the job's next line started; at the last one's end, the job is finished */
static void
step(Job *j)
{
	char *s;
	int quiet, always;

	for(; j->i < j->nline; j->i++){
		s = skipblank(j->line[j->i]);
		quiet = sflag;
		always = j->always[j->i];
		j->ignore = iflag;
		for(;; s++){
			if(*s == '@')
				quiet = 1;
			else if(*s == '-')
				j->ignore = 1;
			else if(*s == '+')
				always = 1;
			else if(!blank(*s))
				break;
		}
		if(*s == 0)
			continue;
		if(!quiet || nflag)
			say(1, s);
		if(nflag && !always)
			continue;
		if((j->pid = osrun(s)) >= 0)
			return;
		fprint(2, "make: can't run rc: %r\n");
		cleanup(j);
		fail(j->n, nil);
		j->n = nil;
		nrunning--;
		return;
	}
	finish(j);
}

static void
start(Node *n)
{
	Recipe *r;
	Job *j;
	char *s;
	int i;

	for(j = jobs; j->n != nil; j++)
		;
	nrunning++;
	r = n->recipe;
	memset(j, 0, sizeof *j);
	j->n = n;
	j->before = *filestat(n);
	j->line = emalloc((r->n + 1) * sizeof j->line[0]);
	j->always = emalloc(r->n + 1);
	for(i = 0; i < r->n; i++){
		here = r->pos;
		s = r->line[i];
		j->always[i] = strstr(s, "$(MAKE)") != nil || strstr(s, "${MAKE}") != nil;
		j->line[i] = expand(s, n);
	}
	j->nline = r->n;
	step(j);
}

/* a job's line has ended: 0 if there are none */
static int
reap(void)
{
	Job *j;
	char *status;
	int pid, ok;

	if((pid = oswait(&status)) < 0)
		return 0;
	for(j = jobs; j < jobs + njobs; j++)
		if(j->n != nil && j->pid == pid)
			break;
	if(j == jobs + njobs){
		free(status);
		return 1;
	}
	ok = success(status) || (j->ignore && !osinterrupted());
	if(ok && (!osinterrupted() || j->i + 1 == j->nline)){
		if(!success(status))
			fprint(2, "make: %s: %s (ignored)\n", j->n->name, status);
		j->i++;
		step(j);
	}else{
		cleanup(j);
		fail(j->n, success(status) ? "interrupted" : status);
		j->n = nil;
		nrunning--;
	}
	free(status);
	return 1;
}

/* is it out of date? */
static int
stale(Node *n)
{
	Node *d, *m;
	int i, k, ng;

	if(n->phony || !filestat(n)->exists || (aflag && n->recipe != nil))
		return 1;
	/* the one that makes several looks at them all; each of the others, at whether it did */
	ng = n->group != nil && n->group->leader == n ? n->group->name.n : 0;
	for(k = 0; k < ng; k++)
		if(!filestat(node(n->group->name.w[k]))->exists)
			return 1;
	for(i = 0; i < n->ndep; i++){
		d = n->dep[i];
		if(d->changed)
			return 1;
		if(n->group != nil && n->group->leader == d)
			continue;
		if(older(n, d))
			return 1;
		for(k = 0; k < ng; k++){
			m = node(n->group->name.w[k]);
			if(older(m, d))
				return 1;
		}
	}
	return 0;
}

/* everything it depends on is done: make it, or see that it needn't be */
static void
consider(Node *n)
{
	Buf b;
	int i, bad;

	bad = 0;
	for(i = 0; i < n->ndep; i++)
		bad |= n->dep[i]->failed;
	for(i = 0; i < n->norder; i++)
		bad |= n->order[i]->failed;
	if(bad){
		fail(n, "not made: what it's made from wasn't");
		return;
	}
	if(!stale(n)){
		done(n, 0);
		return;
	}
	if(n->recipe != nil){
		start(n);
		return;
	}
	if(!n->phony && !n->istarget && !filestat(n)->exists && !(n->group != nil && n->group->leader != n)){
		b = (Buf){nil, 0, 0};
		bufs(&b, "there's no such file, and no rule to make it");
		if(n->parent != nil){
			bufs(&b, ", for ");
			bufs(&b, n->parent->name);
		}
		fail(n, b.s);
		free(b.s);
		return;
	}
	done(n, 1);
}

static int
ready(Node *n)
{
	int i;

	for(i = 0; i < n->ndep; i++)
		if(n->dep[i]->state != Done)
			return 0;
	for(i = 0; i < n->norder; i++)
		if(n->order[i]->state != Done)
			return 0;
	return 1;
}

int
runall(void)
{
	int first, i;

	jobs = emalloc(njobs * sizeof jobs[0]);
	for(first = 0;;){
		for(i = first; i < norder && nrunning < njobs && !stopping; i++){
			if(osinterrupted())
				stopping = 1;
			else if(order[i]->state == Waiting && ready(order[i])){
				order[i]->state = Running;
				consider(order[i]);
			}
		}
		while(first < norder && order[first]->state == Done)
			first++;
		if(nrunning > 0){
			if(!reap())
				break;
			continue;
		}
		if(first == norder || stopping)
			break;
	}
	return nfailed;
}

void
rundown(void)
{
	stopping = 1;
	while(nrunning > 0 && reap())
		;
}
