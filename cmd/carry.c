#include <u.h>
#include <libc.h>
#include <sec.h>

/*
 * carry: run a command on another of the owner's machines with this
 * terminal (docs/network.md, "What travels"; carry(1)), Plan 9's cpu.
 *
 *	carry [-k keys] [-h address] machine [cmd [arg...]]
 *	carry -s [cmd [arg...]]
 *
 * The first makes a sealed call to machine for the carry service and
 * serves it this namespace, as export does, on the link. The other end,
 * seal running carry -s there, mounts that at /mnt/term, binds this
 * terminal's /dev/cons, consctl, kbd and mouse over its own, and runs cmd
 * with rc (rc -i with none). When it ends, so does the link, and carry.
 *
 * Interrupts and the status go on a pipe of carry's own, bound at
 * /mnt/carry in what it serves (docs/network.md, "Sealed links"): this end
 * writes the line "interrupt" for each one typed here, which the far end
 * posts to the command's note group; the far end writes "status" and the
 * command's wait message when it ends.
 */

enum {
	Maxline	= 256,
};

static int near = -1;		/* this end's half of the pipe, data1 */

static int	passnotes(int, int);
static int	readline(int, char*);
static Waitmsg*	waitfor(int);

static void
usage(void)
{
	fprint(2, "usage: carry [-k keys] [-h address] machine [cmd [arg...]]\n\tcarry -s [cmd [arg...]]\n");
	exits("usage");
}

/* the words as rc would take them back: each quoted */
static char*
quoted(int argc, char **argv)
{
	char *s, *p, *q;
	int n, i;

	n = 1;
	for(i = 0; i < argc; i++)
		n += 2*strlen(argv[i]) + 3;
	if((s = malloc(n)) == nil)
		sysfatal("out of memory");
	p = s;
	for(i = 0; i < argc; i++){
		if(i > 0)
			*p++ = ' ';
		*p++ = '\'';
		for(q = argv[i]; *q != 0; q++){
			if(*q == '\'')
				*p++ = '\'';
			*p++ = *q;
		}
		*p++ = '\'';
	}
	*p = 0;
	return s;
}

/* the far end: what the caller serves is its terminal */
static void
answer(int argc, char **argv)
{
	static char *files[] = {"cons", "consctl", "kbd", "mouse"};
	char from[64], to[64], *cmd, *args[5];
	Waitmsg *w;
	Dir d;
	int i, fd, pid, reader;

	rfork(RFNAMEG);
	if(mount(0, -1, "/mnt/term", MREPL, "") < 0)
		sysfatal("mount /mnt/term: %r");
	for(i = 0; i < (int)nelem(files); i++){
		snprint(from, sizeof from, "/mnt/term/dev/%s", files[i]);
		snprint(to, sizeof to, "/dev/%s", files[i]);
		if(dirstat(from, &d) == 0 && dirstat(to, &d) == 0)
			bind(from, to, MREPL);
	}
	if((fd = open("/dev/cons", ORDWR)) < 0)
		sysfatal("/dev/cons: %r");
	dup(fd, 0);
	dup(fd, 1);
	dup(fd, 2);
	if(fd > 2)
		close(fd);
	args[0] = "rc";
	if(argc == 0){
		args[1] = "-i";
		args[2] = nil;
	}else{
		cmd = quoted(argc, argv);
		args[1] = "-c";
		args[2] = cmd;
		args[3] = nil;
	}
	/* the command in a note group of its own, which the interrupts are posted to */
	switch(pid = rfork(RFPROC|RFFDG|RFNOTEG)){
	case -1:
		sysfatal("rfork: %r");
	case 0:
		exec("/bin/rc", args);
		sysfatal("/bin/rc: %r");
	}
	fd = open("/mnt/term/mnt/carry/data", ORDWR);
	reader = fd >= 0 ? passnotes(fd, pid) : -1;
	w = waitfor(pid);
	if(reader > 0)
		postnote(PNPROC, reader, "kill");
	if(w == nil)
		exits("lost the command");
	if(fd >= 0)
		fprint(fd, "status %s\n", w->msg);
	exits(w->msg);
}

/* the far end: each line interrupt from the caller is a note for the command's group; the process reading them */
static int
passnotes(int fd, int pid)
{
	char line[Maxline];
	int rpid;

	switch(rpid = rfork(RFPROC|RFFDG)){
	case -1:
		return -1;
	case 0:
		while(readline(fd, line) >= 0)
			if(strcmp(line, "interrupt") == 0)
				postnote(PNGROUP, pid, "interrupt");
		exits(nil);
	}
	return rpid;
}

/*
 * A line from the pipe, without its newline: 0, or -1 at its end. Bytes
 * are a stream there, so a line may come in pieces, or two in one read:
 * what's after the newline is kept for the next. A line too long is
 * dropped. An interrupted read is tried again.
 */
static int
readline(int fd, char *line)
{
	static char buf[Maxline];
	static int n;
	char err[64], *p;
	int k;

	for(;;){
		if((p = memchr(buf, '\n', n)) != nil){
			*p++ = 0;
			strcpy(line, buf);
			n -= p - buf;
			memmove(buf, p, n);
			return 0;
		}
		if(n == sizeof buf)
			n = 0;
		if((k = read(fd, buf + n, sizeof buf - n)) < 0){
			err[0] = 0;
			errstr(err, sizeof err);
			if(strcmp(err, "interrupted") == 0)
				continue;
			return -1;
		}
		if(k == 0)
			return -1;
		n += k;
	}
}

/* the end of child pid, waited for through interrupts; nil if it isn't to be had */
static Waitmsg*
waitfor(int pid)
{
	char err[64];
	Waitmsg *w;

	for(;;){
		if((w = wait()) == nil){
			err[0] = 0;
			errstr(err, sizeof err);
			if(strcmp(err, "interrupted") == 0)
				continue;
			return nil;
		}
		if(w->pid == pid)
			return w;
		free(w);
	}
}

/* this end: an interrupt typed here is the command's over there; a write to a pipe its far end has left isn't fatal */
static void
onnote(void *u, char *note)
{
	USED(u);
	if(strcmp(note, "interrupt") == 0){
		if(near >= 0)
			write(near, "interrupt\n", 10);
		noted(NCONT);
	}
	noted(strcmp(note, "sys: write on closed pipe") == 0 ? NCONT : NDFLT);
}

void
main(int argc, char **argv)
{
	char *keys, *addr, *svc, *cmd, *args[3], line[Maxline], *status;
	Handshake h;
	int fd, far, pid;

	argv0 = "carry";
	keys = "/n/keys";
	addr = nil;
	far = 0;
	ARGBEGIN{
	case 'k':
		keys = EARGF(usage());
		break;
	case 'h':
		addr = EARGF(usage());
		break;
	case 's':
		far = 1;
		break;
	default:
		usage();
	}ARGEND
	if(far){
		answer(argc, argv);
		exits(nil);
	}
	if(argc < 1)
		usage();
	cmd = argc > 1 ? quoted(argc-1, argv+1) : "";
	svc = malloc(strlen(cmd) + 8);
	if(svc == nil)
		sysfatal("out of memory");
	strcpy(svc, "carry ");
	strcat(svc, cmd);
	rfork(RFNAMEG);
	if(bind("#|", "/mnt/carry", MREPL) < 0 || (near = open("/mnt/carry/data1", ORDWR)) < 0)
		sysfatal("/mnt/carry: %r");
	if((fd = sealdial(keys, argv[0], addr, svc, &h)) < 0)
		sysfatal("%s: %r", argv[0]);
	switch(pid = rfork(RFPROC|RFFDG)){
	case -1:
		sysfatal("rfork: %r");
	case 0:
		/*
		 * export keeps the far end's half open as long as it runs, so
		 * that a read of this end ends with the link even if the far
		 * end never opened it (a pipe's end is closed only once it has
		 * been opened)
		 */
		close(near);
		if(open("/mnt/carry/data", ORDWR) < 0)
			sysfatal("/mnt/carry: %r");
		dup(fd, 0);
		dup(fd, 1);
		if(fd > 1)
			close(fd);
		args[0] = "export";
		args[1] = "-s";
		args[2] = nil;
		exec("/bin/export", args);
		sysfatal("/bin/export: %r");
	}
	close(fd);
	notify(onnote);
	status = "link ended";
	while(readline(near, line) >= 0)
		if(strncmp(line, "status ", 7) == 0){
			status = line + 7;
			break;
		}
	waitfor(pid);
	exits(*status ? status : nil);
}
