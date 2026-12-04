#include <u.h>
#include <libc.h>
#include "thread.h"
#include "threadimpl.h"

/*
 * Procs and threads (thread.h). Each proc has a scheduler that runs on
 * the process's own stack (start.S's, which RFMEM leaves private), and
 * each thread a stack of its own from malloc, in memory every proc shares.
 * A thread gives up the processor by saving its registers (setjmp) and
 * jumping to its proc's scheduler, which jumps into the next ready one;
 * a new thread's first jump lands in threadstart on its new stack.
 *
 * A proc with nothing ready waits in rendezvous on its own address; a
 * thread in another proc that makes one of its threads ready meets it
 * there. New procs are forked by the scheduler, not by the thread asking:
 * a thread's stack is shared memory, and two processes can't both run on
 * it, while the scheduler's stack is the one a child gets its own copy of.
 */

usize mainstacksize __attribute__((weak)) = 64*1024;

Lock	_threadlock;		/* procs, and every channel */
static Proc	*procs;
static Proc	**procp;	/* privalloc's: the proc this process runs */
static long	nextid;

static noreturn void	schedloop(void);

Proc*
_threadproc(void)
{
	return *procp;
}

Thread*
_threadself(void)
{
	return (*procp)->cur;
}

static Proc*
newproc(void)
{
	Proc *p;

	p = mallocz(sizeof *p, 1);
	if(p == nil)
		sysfatal("libthread: no memory for a proc");
	lock(&_threadlock);
	p->next = procs;
	procs = p;
	unlock(&_threadlock);
	return p;
}

/* the first jump into a thread lands here, on its own stack */
static noreturn void
threadstart(void)
{
	Thread *t;

	t = _threadself();
	t->fn(t->arg);
	threadexits(nil);
}

static Thread*
newthread(Proc *p, void (*fn)(void*), void *arg, usize stack)
{
	Thread *t;
	uintptr *sp;

	if(stack < 4096)
		stack = 4096;
	t = mallocz(sizeof *t, 1);
	if(t != nil)
		t->stk = malloc(stack);
	if(t == nil || t->stk == nil)
		sysfatal("libthread: no memory for a thread");
	t->id = ainc(&nextid);
	t->fn = fn;
	t->arg = arg;
	t->proc = p;
	snprint(t->name, sizeof t->name, "thread %d", t->id);
	/*
	 * As if threadstart had been called, in setjmp.S's jmp_buf: on
	 * x86-64 the stack pointer 8 below a 16-byte boundary, on a return
	 * address of 0 that ends backtraces; on AArch64 at the boundary, the
	 * link register threadstart and the frame pointer 0.
	 */
	sp = (uintptr*)(((uintptr)t->stk + stack) & ~(uintptr)15);
#ifdef __x86_64__
	*--sp = 0;
	t->ctx[1] = 0;			/* rbp: the outermost frame */
	t->ctx[6] = (uintptr)sp;
	t->ctx[7] = (uintptr)threadstart;
#else
	t->ctx[10] = 0;			/* x29 */
	t->ctx[11] = (uintptr)threadstart;	/* x30, where longjmp returns */
	t->ctx[12] = (uintptr)sp;
#endif
	lock(&p->lock);
	t->allnext = p->threads;
	p->threads = t;
	p->nthreads++;
	unlock(&p->lock);
	return t;
}

/* t can run: on its proc's queue, and its proc woken if it's waiting for that */
void
_threadready(Thread *t)
{
	Proc *p;

	p = t->proc;
	lock(&p->lock);
	t->state = Ready;
	t->next = nil;
	if(p->tail != nil)
		p->tail->next = t;
	else
		p->head = t;
	p->tail = t;
	if(p->asleep){
		p->asleep = 0;
		unlock(&p->lock);
		while(rendezvous(p, nil) == (void*)-1)
			;		/* a note interrupted us: the proc still waits */
		return;
	}
	unlock(&p->lock);
}

/* the current thread leaves the processor; it comes back here when it's run again */
void
_threadswitch(void)
{
	Thread *t;

	t = _threadself();
	if(setjmp(t->ctx) == 0)
		longjmp(t->proc->sched, 1);
}

static Thread*
nextready(Proc *p)
{
	Thread *t;

	for(;;){
		lock(&p->lock);
		if((t = p->head) != nil){
			p->head = t->next;
			if(p->head == nil)
				p->tail = nil;
			unlock(&p->lock);
			return t;
		}
		p->asleep = 1;
		unlock(&p->lock);
		while(rendezvous(p, nil) == (void*)-1)
			;
	}
}

static void
procunlink(Proc *p)
{
	Proc **l;

	lock(&_threadlock);
	for(l = &procs; *l != nil; l = &(*l)->next)
		if(*l == p){
			*l = p->next;
			break;
		}
	unlock(&_threadlock);
}

/* in the scheduler, on the process's stack: the new proc's process */
static void
forkproc(Proc *np)
{
	int pid;

	pid = rfork(RFPROC|RFMEM|RFNOWAIT);
	if(pid < 0)
		sysfatal("proccreate: %r");
	if(pid == 0){
		*procp = np;
		np->pid = getpid();
		schedloop();
	}
	np->pid = pid;
}

/*
 * The scheduler. Every thread leaving the processor lands at the setjmp,
 * so nothing local lives across it: what it needs is in the proc.
 */
static noreturn void
schedloop(void)
{
	Proc *p;
	Thread *t;
	char msg[ERRMAX];

	setjmp((*procp)->sched);
	p = *procp;
	p->cur = nil;
	if((t = p->dead) != nil){
		p->dead = nil;
		free(t->stk);
		free(t);
		if(p->nthreads == 0){
			strecpy(msg, msg + sizeof msg, p->msg);
			procunlink(p);
			free(p);
			exits(msg);
		}
	}
	if(p->newproc != nil){
		forkproc(p->newproc);
		p->newproc = nil;
	}
	t = nextready(p);
	t->state = Running;
	p->cur = t;
	longjmp(t->ctx, 1);
}

int
threadcreate(void (*fn)(void*), void *arg, usize stack)
{
	Thread *t;

	t = newthread(_threadproc(), fn, arg, stack);
	_threadready(t);
	return t->id;
}

int
proccreate(void (*fn)(void*), void *arg, usize stack)
{
	Proc *p, *np;
	Thread *t;

	np = newproc();
	t = newthread(np, fn, arg, stack);
	t->state = Ready;
	np->head = np->tail = t;
	/* to the scheduler, which forks it, and then runs us again */
	p = _threadproc();
	p->newproc = np;
	_threadready(p->cur);
	_threadswitch();
	return t->id;
}

void
threadexits(char *msg)
{
	Proc *p;
	Thread *t, **l;

	p = _threadproc();
	t = p->cur;
	t->state = Dead;
	lock(&p->lock);
	for(l = &p->threads; *l != nil; l = &(*l)->allnext)
		if(*l == t){
			*l = t->allnext;
			break;
		}
	if(--p->nthreads == 0){
		/* the proc's end: the last thread's word is the process's */
		if(msg != nil)
			strecpy(p->msg, p->msg + sizeof p->msg, msg);
	}
	unlock(&p->lock);
	p->dead = t;		/* freed by the scheduler: we're on its stack */
	longjmp(p->sched, 1);
}

void
threadexitsall(char *msg)
{
	Proc *p;
	int me;

	me = getpid();
	lock(&_threadlock);
	for(p = procs; p != nil; p = p->next)
		if(p->pid != me && p->pid != 0)
			postnote(PNPROC, p->pid, "kill");
	unlock(&_threadlock);
	exits(msg);
}

int
yield(void)
{
	Proc *p;
	Thread *t;
	int n;

	p = _threadproc();
	n = 0;
	lock(&p->lock);
	for(t = p->head; t != nil; t = t->next)
		n++;
	unlock(&p->lock);
	if(n > 0){
		_threadready(p->cur);
		_threadswitch();
	}
	return n;
}

int
threadid(void)
{
	return _threadself()->id;
}

/* the process running thread id: a thread stays in the proc it was made in */
int
threadpid(int id)
{
	Proc *p;
	Thread *t;
	int pid;

	pid = 0;
	lock(&_threadlock);
	for(p = procs; p != nil && pid == 0; p = p->next){
		lock(&p->lock);
		for(t = p->threads; t != nil && pid == 0; t = t->allnext)
			if(t->id == id)
				pid = p->pid;
		unlock(&p->lock);
	}
	unlock(&_threadlock);
	return pid;
}

void
threadsetname(char *name)
{
	Thread *t;

	t = _threadself();
	strecpy(t->name, t->name + sizeof t->name, name);
}

char*
threadgetname(void)
{
	return _threadself()->name;
}

typedef struct Mainargs Mainargs;
struct Mainargs {
	int	argc;
	char	**argv;
};

static void
mainlauncher(void *v)
{
	Mainargs *a;

	a = v;
	threadmain(a->argc, a->argv);
	threadexits(nil);
}

void
main(int argc, char **argv)
{
	static Mainargs a;
	Proc *p;

	procp = (Proc**)privalloc();
	if(procp == nil)
		sysfatal("libthread: no private word");
	p = newproc();
	p->pid = getpid();
	*procp = p;
	a.argc = argc;
	a.argv = argv;
	_threadready(newthread(p, mainlauncher, &a, mainstacksize));
	schedloop();
}
