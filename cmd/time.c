#include <u.h>
#include <libc.h>

/*
 * time command [arg...]: run it, then say on fd 2 the seconds it had in
 * user mode and in the kernel, with those of the children it waited for,
 * and the seconds that passed (time(1), Plan 9's). Its status is the
 * command's. ^C is the command's too: time goes on waiting for its end.
 */

static void
ignore(void *u, char *msg)
{
	USED(u);
	noted(strcmp(msg, "interrupt") == 0 ? NCONT : NDFLT);
}

/* as rc finds it: a name with no slash is in /bin, and so is usb/start if there's no such file from here */
static void
run(char **argv)
{
	char err[ERRMAX], *path, *s;

	s = argv[0];
	if(strchr(s, '/') != nil || s[0] == '#')
		exec(s, argv);
	else
		werrstr("file does not exist");
	err[0] = 0;
	errstr(err, sizeof err);
	if(s[0] != '/' && s[0] != '#' && s[0] != '.' && strcmp(err, "file does not exist") == 0){
		if((path = smprint("/bin/%s", s)) == nil)
			sysfatal("no memory");
		exec(path, argv);
		errstr(err, sizeof err);
	}
	fprint(2, "%s: %s\n", s, err);
	exits(err);
}

void
main(int argc, char *argv[])
{
	Waitmsg *w;
	int pid, i;

	if(argc < 2 || argv[1][0] == '-'){	/* an option of a time to come, not a command */
		fprint(2, "usage: time command [arg...]\n");
		exits("usage");
	}
	switch(pid = fork()){
	case -1:
		sysfatal("fork: %r");
	case 0:
		run(argv + 1);
	}
	notify(ignore);
	while((w = wait()) == nil || w->pid != pid){
		if(w == nil){
			char err[ERRMAX];

			err[0] = 0;
			errstr(err, sizeof err);
			if(strcmp(err, "interrupted") != 0)
				sysfatal("wait: %s", err);
		}
		free(w);
	}
	for(i = 0; i < 3; i++)
		fprint(2, "%ld.%02ld%c ", w->time[i]/1000, w->time[i]%1000/10, "usr"[i]);
	for(i = 1; i < argc; i++)
		fprint(2, " %s", argv[i]);
	fprint(2, "\n");
	exits(w->msg);
}
