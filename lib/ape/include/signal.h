/*
 * signal.h: signals made of notes (signal.c). A handler is called from
 * the note handler with the signal the note maps to (interrupt is SIGINT,
 * alarm SIGALRM, sys: trap: ... SIGSEGV, SIGFPE or SIGILL); returning
 * from it goes on. kill posts the note. Masks are kept and do nothing.
 */
#ifndef _APE_SIGNAL_H
#define _APE_SIGNAL_H

#include <sys/types.h>

typedef int	sig_atomic_t;
typedef unsigned long	sigset_t;

#define SIG_DFL		((void (*)(int))0)
#define SIG_IGN		((void (*)(int))1)
#define SIG_ERR		((void (*)(int))-1)

#define SIGHUP		1
#define SIGINT		2
#define SIGQUIT		3
#define SIGILL		4
#define SIGTRAP		5
#define SIGABRT		6
#define SIGBUS		7
#define SIGFPE		8
#define SIGKILL		9
#define SIGUSR1		10
#define SIGSEGV		11
#define SIGUSR2		12
#define SIGPIPE		13
#define SIGALRM		14
#define SIGTERM		15
#define SIGCHLD		17
#define NSIG		32

struct sigaction {
	void	(*sa_handler)(int);
	sigset_t	sa_mask;
	int	sa_flags;
};

#define SIG_BLOCK	0
#define SIG_UNBLOCK	1
#define SIG_SETMASK	2

void	(*signal(int, void (*)(int)))(int);
int	raise(int);
int	kill(pid_t, int);
int	sigaction(int, const struct sigaction*, struct sigaction*);
int	sigemptyset(sigset_t*);
int	sigfillset(sigset_t*);
int	sigaddset(sigset_t*, int);
int	sigdelset(sigset_t*, int);
int	sigismember(const sigset_t*, int);
int	sigprocmask(int, const sigset_t*, sigset_t*);

#endif
