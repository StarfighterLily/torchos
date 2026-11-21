#include <u.h>
#include <libc.h>

/*
 * Processes as Plan 9's library has them, on rfork and await
 * (docs/abi.md): fork shares nothing but the namespace and the
 * environment; wait parses await's "pid user sys real 'msg'".
 */

int
fork(void)
{
	return rfork(RFPROC|RFFDG);
}

Waitmsg*
wait(void)
{
	char buf[512], *f[5];
	Waitmsg *w;
	int n, l;

	n = await(buf, sizeof buf - 1);
	if(n < 0)
		return nil;
	buf[n] = 0;
	if(tokenize(buf, f, 5) != 5){
		werrstr("wait: bad message");
		return nil;
	}
	l = strlen(f[4]);
	if((w = malloc(sizeof *w + l + 1)) == nil)
		return nil;
	w->pid = atoi(f[0]);
	w->time[0] = strtol(f[1], nil, 10);
	w->time[1] = strtol(f[2], nil, 10);
	w->time[2] = strtol(f[3], nil, 10);
	w->msg = (char*)(w + 1);
	memmove(w->msg, f[4], l + 1);
	return w;
}

/* the next child's pid, its status thrown away */
int
waitpid(void)
{
	Waitmsg *w;
	int pid;

	if((w = wait()) == nil)
		return -1;
	pid = w->pid;
	free(w);
	return pid;
}

/* post a note to a process or its note group, through /proc */
int
postnote(int group, int pid, char *note)
{
	char name[64];
	int fd, n;

	snprint(name, sizeof name, "/proc/%d/%s", pid, group == PNGROUP ? "notepg" : "note");
	if((fd = open(name, OWRITE)) < 0)
		return -1;
	n = strlen(note);
	if(write(fd, note, n) != n){
		close(fd);
		return -1;
	}
	close(fd);
	return 0;
}

/* end with a fault, as Plan 9's does, so the parent sees how */
void
abort(void)
{
	for(;;)
		__builtin_trap();
}
