/*
 * signal.c: signals as notes (signal.h). The first handler set installs
 * a note handler, which maps the note to a signal and calls that signal's
 * handler, then goes on (noted NCONT); a note with no handler, or SIG_DFL,
 * ends the process as it would have (NDFLT). A trap's note goes on to the
 * same instruction, so a handler for one had better not return.
 */
#include <signal.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>
#include "sys9.h"

static void	(*handlers[NSIG])(int);
static int	installed;

static struct {
	char	*note;
	int	sig;
} notes[] = {
	{"interrupt", SIGINT},
	{"hangup", SIGHUP},
	{"alarm", SIGALRM},
	{"kill", SIGTERM},
	{"usr1", SIGUSR1},
	{"usr2", SIGUSR2},
	{"sys: write on closed pipe", SIGPIPE},
	{"sys: trap: fault", SIGSEGV},
	{"sys: trap: divide", SIGFPE},
	{"sys: trap: illegal", SIGILL},
	{"sys: trap", SIGTRAP},
	{"abort", SIGABRT},
};

static int
sigof(const char *note)
{
	unsigned i;

	for(i = 0; i < sizeof notes/sizeof notes[0]; i++)
		if(strncmp(note, notes[i].note, strlen(notes[i].note)) == 0)
			return notes[i].sig;
	return 0;
}

static char*
noteof(int sig)
{
	unsigned i;

	for(i = 0; i < sizeof notes/sizeof notes[0]; i++)
		if(notes[i].sig == sig)
			return notes[i].note;
	return NULL;
}

static void
onnote(void *u, char *note)
{
	void (*h)(int);
	int sig;

	(void)u;
	sig = sigof(note);
	if(sig == 0)
		_NOTED(_NDFLT);
	h = handlers[sig];
	if(h == SIG_DFL)
		_NOTED(_NDFLT);
	if(h != SIG_IGN)
		h(sig);
	_NOTED(_NCONT);
}

void
(*signal(int sig, void (*h)(int)))(int)
{
	void (*old)(int);

	if(sig <= 0 || sig >= NSIG || sig == SIGKILL){
		errno = EINVAL;
		return SIG_ERR;
	}
	if(!installed){
		_NOTIFY(onnote);
		installed = 1;
	}
	old = handlers[sig];
	handlers[sig] = h;
	return old;
}

int
sigaction(int sig, const struct sigaction *act, struct sigaction *old)
{
	void (*h)(int);

	if(sig <= 0 || sig >= NSIG){
		errno = EINVAL;
		return -1;
	}
	if(old != NULL){
		memset(old, 0, sizeof *old);
		old->sa_handler = handlers[sig];
	}
	if(act != NULL){
		h = signal(sig, act->sa_handler);
		if(h == SIG_ERR)
			return -1;
	}
	return 0;
}

int
raise(int sig)
{
	void (*h)(int);
	char *n;

	if(sig <= 0 || sig >= NSIG){
		errno = EINVAL;
		return -1;
	}
	h = handlers[sig];
	if(h == SIG_IGN)
		return 0;
	if(h != SIG_DFL){
		h(sig);
		return 0;
	}
	if(sig == SIGABRT)
		abort();
	fflush(NULL);
	n = noteof(sig);
	_EXITS(n != NULL ? n : "signal");
}

int
kill(pid_t pid, int sig)
{
	char *n, buf[32];

	if(sig == 0){
		snprintf(buf, sizeof buf, "/proc/%d", pid);
		_Dir d;
		if(_DIRSTAT(buf, &d) < 0)
			return _syserr();
		return 0;
	}
	if((n = noteof(sig)) == NULL){
		errno = EINVAL;
		return -1;
	}
	if(pid < 0){
		if(_POSTNOTE(_PNGROUP, -pid, n) < 0)
			return _syserr();
		return 0;
	}
	if(_POSTNOTE(_PNPROC, pid, n) < 0)
		return _syserr();
	return 0;
}

/* a signal's name is the note that brings it, as a Torch user sees it */
char*
strsignal(int sig)
{
	static char unknown[32];
	char *n;

	if((n = noteof(sig)) != NULL)
		return n;
	snprintf(unknown, sizeof unknown, "signal %d", sig);
	return unknown;
}

int sigemptyset(sigset_t *s) { *s = 0; return 0; }
int sigfillset(sigset_t *s) { *s = ~0UL; return 0; }
int sigaddset(sigset_t *s, int sig) { *s |= 1UL << sig; return 0; }
int sigdelset(sigset_t *s, int sig) { *s &= ~(1UL << sig); return 0; }
int sigismember(const sigset_t *s, int sig) { return (*s >> sig) & 1; }

int
sigprocmask(int how, const sigset_t *set, sigset_t *old)
{
	(void)how;
	(void)set;
	if(old != NULL)
		*old = 0;
	return 0;
}
