#include <u.h>
#include <libc.h>

/*
 * login line [setting...]: a shell on a serial line that isn't the
 * console's (login(8)): login eia1, login eia1 b9600. It waits for Enter
 * there, and runs rc with the line as its /dev/cons; when that has ended it
 * waits again. One owner, so there's no name or password to ask for
 * (docs/design.md, principle 1). The settings go to the line's ctl file.
 *
 * It says nothing until someone has pressed Enter: what's at the other end
 * may be another machine's login, and each would take the other's words for
 * a line typed.
 *
 * The shell has a note group of its own, and so has login: ^C goes to
 * whoever last opened the terminal to read, so login opens it again after
 * each shell. Between the two is a leader, in the shell's group: when the
 * shell has ended, killed perhaps with a program of its still reading the
 * terminal, the leader kills the group, or that program would have half of
 * what the next shell is typed.
 */

static void
usage(void)
{
	fprint(2, "usage: login line [setting ...]\n");
	exits("usage");
}

static void
ignore(void *u, char *msg)
{
	USED(u);
	noted(strcmp(msg, "interrupt") == 0 ? NCONT : NDFLT);
}

static void
ctl(char *file, char *msg)
{
	int fd;

	if((fd = open(file, OWRITE)) < 0 || write(fd, msg, strlen(msg)) < 0)
		sysfatal("%s: %r", file);
	close(fd);
}

/* the terminal opened to read, as fd 0 */
static void
opencons(void)
{
	close(0);
	if(open("/dev/cons", OREAD) != 0)
		sysfatal("/dev/cons: %r");
}

/* one login to a line, or they'd share out what's typed there: a post that goes when this login, and its shell, have */
static void
claim(char *line)
{
	char name[64], err[ERRMAX];

	snprint(name, sizeof name, "#s/login.%s", line);
	if(create(name, OWRITE|ORCLOSE|OCEXEC, 0600) >= 0)
		return;
	snprint(err, sizeof err, "%r");
	if(strstr(err, "exists") != nil)
		sysfatal("%s has a login already", line);
	sysfatal("%s: %s", name, err);
}

/* Enter pressed; whatever was typed before it is nobody's */
static void
waitenter(void)
{
	char buf[256];
	long n;

	for(;;){
		n = read(0, buf, sizeof buf);
		if(n > 0 && buf[n-1] == '\n')
			return;
		if(n < 0){
			snprint(buf, sizeof buf, "%r");
			if(strcmp(buf, "interrupted") != 0)
				sysfatal("/dev/cons: %r");
		}
	}
}

static void
motd(void)
{
	char buf[1024];
	long n;
	int fd;

	if((fd = open("/lib/motd", OREAD)) < 0)
		return;
	while((n = read(fd, buf, sizeof buf)) > 0)
		write(1, buf, n);
	close(fd);
}

static void
shell(char *line)
{
	char *argv[] = {"rc", "-i", nil};

	notify(nil);
	opencons();
	close(1);
	if(open("/dev/cons", OWRITE) != 1)
		exits("no /dev/cons");
	dup(1, 2);
	print("Torch on %s\n", line);
	motd();
	exec("/bin/rc", argv);
	sysfatal("/bin/rc: %r");
}

/* until pid, a child, has ended */
static void
waitfor(int pid)
{
	char err[ERRMAX];
	Waitmsg *w;
	int done;

	for(done = 0; !done; ){
		if((w = wait()) == nil){
			snprint(err, sizeof err, "%r");
			if(strcmp(err, "interrupted") != 0)
				return;
			continue;
		}
		done = w->pid == pid;
		free(w);
	}
}

static void
session(char *line)
{
	int pid, rc;

	if((pid = rfork(RFPROC|RFFDG|RFNOTEG)) < 0){
		fprint(2, "login: %s: rfork: %r\n", line);
		sleep(1000);
		return;
	}
	if(pid > 0){
		waitfor(pid);
		return;
	}
	/* the leader. The shell's namespace and environment are its own, and end with it */
	if((rc = rfork(RFPROC|RFFDG|RFNAMEG|RFENVG)) == 0)
		shell(line);
	if(rc < 0)
		fprint(2, "login: %s: rfork: %r\n", line);
	else
		waitfor(rc);
	postnote(PNGROUP, getpid(), "kill");
	exits(nil);
}

void
main(int argc, char **argv)
{
	char *line, *cons, *consctl, *lctl;

	argv0 = "login";
	ARGBEGIN{
	default:
		usage();
	}ARGEND
	if(argc < 1)
		usage();
	line = argv[0];
	if(strncmp(line, "/dev/", 5) == 0)
		line += 5;
	cons = smprint("#t/%scons", line);
	consctl = smprint("#t/%sconsctl", line);
	lctl = smprint("#t/%sctl", line);
	if(cons == nil || consctl == nil || lctl == nil)
		sysfatal("no memory");

	/* before it's opened, which has ^C come here: a line that has a login is left as it is */
	claim(line);
	if(rfork(RFNAMEG|RFENVG|RFNOTEG|RFFDG) < 0)
		sysfatal("rfork: %r");
	/* kept open: a terminal nobody has open forgets what was typed, an Enter ahead of the next read too */
	if(open(cons, ORDWR|OCEXEC) < 0)
		sysfatal("%s: %r", cons);
	notify(ignore);
	if(bind(cons, "/dev/cons", MREPL) < 0)
		sysfatal("%s: %r", cons);
	if(bind(consctl, "/dev/consctl", MREPL) < 0)
		sysfatal("%s: %r", consctl);
	opencons();
	for(int i = 1; i < argc; i++)
		ctl(lctl, argv[i]);
	for(;;){
		/* as the last shell's programs may not have left it */
		ctl("/dev/consctl", "rawoff\necho on\nhistory on");
		waitenter();
		session(line);
		opencons();
	}
}
