/*
 * thread.h: libthread, Plan 9's (docs/userland.md, "Libraries"). A
 * program is procs, which are processes sharing memory (rfork's RFMEM),
 * and each proc runs threads, coroutines that give up the processor only
 * by waiting on a channel or yielding. Threads talk over channels: send
 * and recv wait for the other side, or for room in a buffered channel;
 * alt waits on several at once.
 *
 * A program that uses it defines threadmain instead of main, and is
 * given mainstacksize bytes of stack for it.
 */

typedef struct Alt	Alt;
typedef struct Channel	Channel;
typedef struct Thread	Thread;

enum {
	/* Alt.op */
	CHANEND,	/* the end of the array: alt waits */
	CHANSND,
	CHANRCV,
	CHANNOP,	/* skipped */
	CHANNOBLK,	/* the end of the array: alt doesn't wait, and returns its index */
};

struct Alt {
	Channel	*c;
	void	*v;		/* what's sent, or where what's received goes */
	int	op;

	/* the library's */
	Thread	*thread;
	Alt	*qnext;		/* on the channel's queue of senders or receivers */
};

Channel*	chancreate(int elemsize, int bufsize);
void	chanfree(Channel*);
int	alt(Alt*);		/* the index of the one that happened */
int	send(Channel*, void*);	/* 1 */
int	recv(Channel*, void*);
int	nbsend(Channel*, void*);	/* 1 if it went now, 0 if it would have waited */
int	nbrecv(Channel*, void*);
int	sendp(Channel*, void*);	/* channels of pointers */
void*	recvp(Channel*);
void*	nbrecvp(Channel*);
int	nbsendp(Channel*, void*);
int	sendul(Channel*, uintptr);	/* channels of integers */
uintptr	recvul(Channel*);

int	threadcreate(void (*fn)(void*), void *arg, usize stack);	/* in this proc: its id */
int	proccreate(void (*fn)(void*), void *arg, usize stack);	/* in a new proc: its first thread's id */
noreturn void	threadexits(char*);	/* this thread; the proc too if it was its last */
noreturn void	threadexitsall(char*);	/* every proc of the program */
int	yield(void);		/* let this proc's other threads run first: how many were waiting */
int	threadid(void);
int	threadpid(int id);	/* the process running thread id: 0 if there's none */
void	threadsetname(char*);
char*	threadgetname(void);

void	threadmain(int, char**);	/* the program's */
extern usize	mainstacksize;
