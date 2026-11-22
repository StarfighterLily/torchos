#include <u.h>
#include <libc.h>

/*
 * init: process 1 (docs/userland.md, "Startup"). It runs /lib/startup
 * with rc, then rc -i on the console, in a note group of its own (so
 * ^C reaches the shell and what it runs, not init). A shell that dies
 * of a note (killed, a fault) is replaced; one that ends of itself
 * (exit, Ctrl+D) ends init, and so the machine. init ignores notes.
 *
 * The namespace is made again from /lib/namespace (newns), from a clean
 * one whose / is the boot image. Until N5 brings disks there is no root
 * to find, so the command line in /dev/bootargs isn't read yet.
 */

static void
ignore(void *u, char *msg)
{
	USED(u);
	USED(msg);
	noted(NCONT);
}

/* run argv in a child and wait for it; its end in buf */
static void
run(char **argv, int noteg, char *buf, int n)
{
	Waitmsg *w;
	int pid;

	switch(pid = rfork(RFPROC|RFFDG|RFENVG|(noteg ? RFNOTEG : 0))){
	case -1:
		fprint(2, "init: fork: %r\n");
		snprint(buf, n, "fork failed");
		return;
	case 0:
		notify(nil);
		if(noteg){
			/* the console's ^C goes to the group that opened it to read last: this one */
			close(0);
			if(open("/dev/cons", OREAD) != 0)
				exits("no console");
		}
		exec(argv[0], argv);
		fprint(2, "init: %s: %r\n", argv[0]);
		exits("exec failed");
	}
	for(;;){
		if((w = wait()) == nil){
			/* a note (ignored, but it ends the wait) isn't the shell's end */
			snprint(buf, n, "%r");
			if(strcmp(buf, "interrupted") == 0)
				continue;
			snprint(buf, n, "no child");
			return;
		}
		if(w->pid == pid)
			break;
		free(w);
	}
	snprint(buf, n, "%s", w->msg);
	free(w);
}

/* did the shell die of a note, rather than end of itself? */
static int
killed(char *msg)
{
	return strcmp(msg, "kill") == 0 || strncmp(msg, "sys: ", 5) == 0;
}

void
main(int argc, char *argv[])
{
	char *startup[] = {"/bin/rc", "/lib/startup", nil};
	char *shell[] = {"/bin/rc", "-i", nil};
	char msg[ERRMAX];
	Dir d;

	USED(argc);
	USED(argv);
	notify(ignore);
	/* a line that fails has said why itself; the rest still made the namespace */
	newns(nil, "/lib/namespace");
	if(dirstat("/lib/startup", &d) == 0)
		run(startup, 0, msg, sizeof msg);
	for(;;){
		run(shell, 1, msg, sizeof msg);
		if(!killed(msg))
			break;
		fprint(2, "init: rc died: %s; starting another\n", msg);
	}
	exits(nil);
}
