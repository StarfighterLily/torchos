/*
 * threadimpl.h: libthread's own structures (thread.c, channel.c).
 */

typedef struct Proc	Proc;

enum {
	/* Thread.state */
	Ready = 1,
	Running,
	Blocked,	/* in alt */
	Dead,
};

struct Thread {
	jmp_buf	ctx;		/* its registers while it's off the processor */
	int	id;
	char	name[32];
	Proc	*proc;		/* the proc it runs in, always */
	void	(*fn)(void*);
	void	*arg;
	uchar	*stk;
	int	state;
	Thread	*next;		/* on its proc's queue of those ready */
	Thread	*allnext;	/* on its proc's list of all its threads */
	Alt	*alt;		/* blocked in alt: on these */
	int	altc;		/* and woken by this one */
};

struct Proc {
	jmp_buf	sched;		/* the scheduler's place, on the process's stack */
	int	pid;
	Lock	lock;		/* head, tail, asleep, threads, nthreads */
	Thread	*head, *tail;	/* ready to run */
	Thread	*threads;	/* all of them */
	int	nthreads;
	int	asleep;		/* waiting in rendezvous for a thread to be ready */
	Thread	*cur;
	Thread	*dead;		/* to be freed by the scheduler */
	Proc	*newproc;	/* to be forked by the scheduler */
	Proc	*next;		/* every proc */
	char	msg[ERRMAX];	/* the proc's end: its last thread's */
};

extern Lock	_threadlock;
Proc*	_threadproc(void);
Thread*	_threadself(void);
void	_threadready(Thread*);
void	_threadswitch(void);
