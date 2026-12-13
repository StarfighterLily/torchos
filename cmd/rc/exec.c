#include "rc.h"

/*
 * exec.c: running the tree. A program runs in a child made by rfork
 * with its own copy of the file descriptors and the environment (so
 * what's written to /env for it doesn't reach the shell's); a command
 * that is the last thing a forked shell does is exec'd in place, so a
 * pipeline of programs is just those programs. Built-ins, functions and
 * { } run in the shell itself, their redirections undone after.
 *
 * Status is text: empty is success. A pipeline's is its commands'
 * joined by |. ^C posts interrupt to the shell and what it's running
 * (they share a note group; & jobs get one of their own): the shell
 * waits for its children, and then gives up on the rest of the command.
 */

enum {
	Nended	= 32,	/* children that ended while we waited for another */
};

typedef struct Ended Ended;
struct Ended {
	int	pid;
	char	*msg;	/* malloc'd */
};

static Ended ended[Nended];
static int nended;

static char *lastmsg;	/* waitfor's: malloc'd */
static int heard;	/* a child ended after ^C came, and its status says what it made of it */

/* note a child's end for a later waitfor; the oldest is dropped when full */
static void
keepended(Waitmsg *w)
{
	if(nended == Nended){
		free(ended[0].msg);
		memmove(ended, ended + 1, (Nended - 1) * sizeof ended[0]);
		nended--;
	}
	ended[nended].pid = w->pid;
	ended[nended].msg = estrdup(w->msg);
	nended++;
}

static void
setlast(char *msg)
{
	free(lastmsg);
	lastmsg = estrdup(msg);
}

/*
 * Wait for pid to end, keeping others that end meanwhile; its status
 * goes in $status. A note (^C) doesn't stop the wait: the child had it
 * too. Returns -1 if there's no such child.
 */
int
waitfor(int pid)
{
	char err[ERRMAX];
	Waitmsg *w;
	int i;

	for(i = 0; i < nended; i++)
		if(ended[i].pid == pid){
			setlast(ended[i].msg);
			free(ended[i].msg);
			memmove(ended + i, ended + i + 1, (nended - i - 1) * sizeof ended[0]);
			nended--;
			setstatus(lastmsg);
			heard |= interrupted;
			return 0;
		}
	for(;;){
		if((w = wait()) == nil){
			errstr(err, sizeof err);
			if(strcmp(err, "interrupted") == 0)
				continue;
			setlast(err);
			return -1;
		}
		if(w->pid == pid){
			setlast(w->msg);
			setstatus(w->msg);
			heard |= interrupted;
			free(w);
			return 0;
		}
		keepended(w);
		free(w);
	}
}

/* any child that is still to end: for the wait built-in */
int
waitany(void)
{
	char err[ERRMAX];
	Waitmsg *w;
	int pid;

	if(nended > 0){
		pid = ended[0].pid;
		return waitfor(pid) < 0 ? -1 : pid;
	}
	for(;;){
		if((w = wait()) != nil)
			break;
		errstr(err, sizeof err);
		if(strcmp(err, "interrupted") != 0 || interrupted)
			return -1;
	}
	setstatus(w->msg);
	pid = w->pid;
	free(w);
	return pid;
}

/* a child of the shell: a forked shell is not interactive, and an error ends it */
int
dofork(int flags)
{
	int pid;

	pid = rfork(RFPROC|RFFDG|RFENVG|flags);
	if(pid < 0)
		rcerror("fork: %r");
	if(pid == 0){
		interactive = 0;
		nended = 0;
	}
	return pid;
}

/*
 * After a command: if ^C came, give up on what's left of this one. A
 * child that ended after it had the note too, so its status stands (a
 * program that catches interrupt, as carry and ed do, may end well);
 * with none, a true status becomes interrupt.
 */
static void
checkintr(void)
{
	int h;

	h = heard;
	heard = 0;
	if(!interrupted)
		return;
	interrupted = 0;
	if(!interactive)
		exits("interrupt");
	if(truestatus() && !h)
		setstatus("interrupt");
	abandon();
}

/* a redirection's file: one name */
static char*
redirname(Node *r)
{
	Word *w;

	w = eval(r->a);
	if(count(w) != 1){
		fprint(2, "rc: a redirection needs one file name, not %d\n", count(w));
		return nil;
	}
	return w->s;
}

/* the redirections in chain r; with save, undo puts them back; -1 (status set) if one failed */
static int
redirs(Node *r, int save)
{
	char *name;
	int fd;

	for(; r != nil; r = r->next){
		fd = -1;
		switch(r->type){
		case Rwrite:
		case Rappend:
		case Rread:
		case Rrdwr:
			if((name = redirname(r)) == nil){
				setstatus("bad redirection");
				return -1;
			}
			if(save)
				pushundo(Ufd, r->fd0, nil, nil);	/* before the open, which may get that very fd */
			if(r->type == Rwrite)
				fd = create(name, OWRITE, 0666);
			else if(r->type == Rappend){
				if((fd = open(name, OWRITE)) < 0)
					fd = create(name, OWRITE, 0666);
				if(fd >= 0)
					seek(fd, 0, 2);
			}else
				fd = open(name, r->type == Rread ? OREAD : ORDWR);
			if(fd < 0){
				char err[ERRMAX];

				errstr(err, sizeof err);
				fprint(2, "rc: %s: %s\n", name, err);
				setstatus(err);
				return -1;
			}
			if(fd != r->fd0){
				dup(fd, r->fd0);
				close(fd);
			}
			break;
		case Rdup:
			if(save)
				pushundo(Ufd, r->fd0, nil, nil);
			if(dup(r->fd1, r->fd0) < 0){
				fprint(2, "rc: >[%d=%d]: %r\n", r->fd0, r->fd1);
				setstatus("bad redirection");
				return -1;
			}
			break;
		case Rclose:
			if(save)
				pushundo(Ufd, r->fd0, nil, nil);
			close(r->fd0);
			break;
		}
	}
	return 0;
}

void
doredir(Node *r)
{
	if(redirs(r, 0) < 0)
		exits(getstatus());
}

/* exec the program args names; never returns: a failure ends the child with why */
void
execute(Word *args, Node *r)
{
	char **argv, *path, err[ERRMAX];
	Word *w;
	int n, i;

	doredir(r);
	exportenv();
	n = count(args);
	argv = talloc((n + 1) * sizeof *argv);
	for(i = 0, w = args; w != nil; w = w->next)
		argv[i++] = w->s;
	argv[i] = nil;
	path = args->s;
	if(strchr(path, '/') == nil && path[0] != '#')
		path = flatten(newword("/bin", newword(path, nil)), "/");
	exec(path, argv);
	errstr(err, sizeof err);
	/* usb/start, if it's nothing from here, is a program of /bin/usb */
	if(path == args->s && path[0] != '/' && path[0] != '#' && path[0] != '.' && strcmp(err, "file does not exist") == 0){
		exec(flatten(newword("/bin", newword(path, nil)), "/"), argv);
		errstr(err, sizeof err);
	}
	fprint(2, "%s: %s\n", args->s, err);
	exits(err);
}

static void
callfn(Fn *f, Word *args, Node *r)
{
	int d;

	if(depth >= Ndepth)
		rcerror("function calls nested too deep");
	d = undodepth();
	if(redirs(r, 1) < 0){
		undo(d);
		return;
	}
	localvar("*", args);
	depth++;
	run(f->body);
	depth--;
	undo(d);
}

/* a simple command; in a forked shell, with last set, a program is exec'd in place */
static void
simple(Node *n, int last)
{
	Builtin *b;
	Word *args;
	Fn *f;
	int pid, d;

	args = evallist(n->a);
	if(args == nil){
		/* redirections alone: files made or opened, and nothing run */
		d = undodepth();
		if(redirs(n->r, 1) == 0)
			setstatus("");
		undo(d);
		return;
	}
	if((f = lookfn(args->s)) != nil){
		callfn(f, args->next, n->r);
		return;
	}
	if((b = lookbuiltin(args->s)) != nil){
		d = undodepth();
		if(redirs(n->r, 1) == 0)
			b(args);
		undo(d);
		return;
	}
	if(last)
		execute(args, n->r);
	if((pid = dofork(0)) == 0)
		execute(args, n->r);
	waitfor(pid);
}

/* a |[fd0=fd1] b, and the pipes to its left: every command at once, waited for in turn */
static void
pipeline(Node *n)
{
	Node *cmds[64], *pipes[64];
	char *status, *s;
	int pids[64], fd[2], next, ncmd, i, k;

	/* the tree leans left: ((a|b)|c) */
	ncmd = 0;
	for(; n->type == Npipe; n = n->a){
		if(ncmd >= (int)nelem(cmds) - 1)
			rcerror("pipeline too long");
		pipes[ncmd] = n;
		cmds[ncmd++] = n->b;
	}
	cmds[ncmd++] = n;
	/* reverse, so cmds[0] is the first; pipes[i] joins cmds[i] and cmds[i+1] */
	for(i = 0; i < ncmd/2; i++){
		n = cmds[i];
		cmds[i] = cmds[ncmd-1-i];
		cmds[ncmd-1-i] = n;
	}
	for(i = 0; i < (ncmd-1)/2; i++){
		n = pipes[i];
		pipes[i] = pipes[ncmd-2-i];
		pipes[ncmd-2-i] = n;
	}
	/*
	 * Started from the last to the first, so every command in the
	 * pipeline exists before the first one runs: ps | wc -l always
	 * counts both. next is the writing end of the pipe to cmds[i]'s right.
	 */
	next = -1;
	for(i = ncmd - 1; i >= 0; i--){
		fd[0] = fd[1] = -1;
		if(i > 0 && pipe(fd) < 0){
			fprint(2, "rc: pipe: %r\n");
			break;
		}
		if((pids[i] = dofork(0)) == 0){
			if(fd[0] >= 0){
				dup(fd[0], pipes[i-1]->fd1);
				close(fd[0]);
				close(fd[1]);
			}
			if(next >= 0){
				dup(next, pipes[i]->fd0);
				close(next);
			}
			runlast(cmds[i]);
		}
		if(next >= 0)
			close(next);
		if(fd[0] >= 0)
			close(fd[0]);
		next = fd[1];
	}
	k = i + 1;		/* the first command started */
	if(next >= 0)
		close(next);
	status = nil;
	for(i = k; i < ncmd; i++){
		waitfor(pids[i]);
		s = smprint("%s%s%s", status != nil ? status : "", i > k ? "|" : "", lastmsg);
		free(status);
		status = s;
	}
	setstatus(status != nil ? status : "");
	free(status);
}

/* the patterns among words (marks kept) against the subject flattened, as Plan 9's ~ does */
static int
matches(char *subject, Node *pats)
{
	Word *w;

	for(; pats != nil; pats = pats->next)
		for(w = evalnoglob(pats); w != nil; w = w->next)
			if(match(subject, w->s))
				return 1;
	return 0;
}

static char*
subject(Node *n)
{
	Word *w, *head, **tail;

	head = nil;
	tail = &head;
	for(w = evalnoglob(n); w != nil; w = w->next){
		*tail = newword(unglob(w->s), nil);
		tail = &(*tail)->next;
	}
	return flatten(head, " ");
}

static int
iscase(Node *c)
{
	return c->type == Nsimple && c->a != nil && c->a->type == Nword && !c->a->quoted
		&& strcmp(c->a->s, "case") == 0;
}

static void
doswitch(Node *n)
{
	char *subj;
	Node *c;
	int on;

	subj = subject(n->v);
	on = 0;
	for(c = n->a->a; c != nil; c = c->next){
		if(iscase(c)){
			if(on)
				break;
			on = matches(subj, c->a->next);
			continue;
		}
		if(on)
			run(c);
	}
}

static char*
name(Node *n)
{
	Word *w;

	w = eval(n);
	if(count(w) != 1)
		rcerror("variable name not singleton");
	return w->s;
}

void
run(Node *n)
{
	void *mark, *imark;
	Word *list, *w;
	char *v;
	int pid, d;

	if(n == nil)
		return;
	checkintr();
	mark = tmark();
	switch(n->type){
	case Nseq:
		for(n = n->a; n != nil; n = n->next)
			run(n);
		break;
	case Nsimple:
		simple(n, 0);
		break;
	case Nasync:
		if((pid = dofork(RFNOTEG)) == 0)
			runlast(n->a);
		setvarstr("apid", smprint("%d", pid));
		break;
	case Nandand:
		run(n->a);
		if(truestatus())
			run(n->b);
		break;
	case Noror:
		run(n->a);
		if(!truestatus())
			run(n->b);
		break;
	case Npipe:
		pipeline(n);
		break;
	case Nbang:
		run(n->a);
		setstatus(truestatus() ? "false" : "");
		break;
	case Nsubshell:
		/* a copy of the namespace too, so its binds stay inside (docs/userland.md) */
		if((pid = dofork(RFNAMEG)) == 0)
			runlast(n->a);
		waitfor(pid);
		break;
	case Nbrace:
		d = undodepth();
		if(redirs(n->r, 1) == 0)
			run(n->a);
		undo(d);
		break;
	case Nif:
		run(n->a);
		if(truestatus()){
			ifnot = 0;
			run(n->b);
		}else
			ifnot = 1;
		break;
	case Nifnot:
		if(ifnot)
			run(n->a);
		break;
	case Nfor:
		v = name(n->v);
		list = n->noin ? getvar("*") : evallist(n->a);
		list = copywords(list);		/* $* may change in the body */
		imark = tmark();
		for(w = list; w != nil; w = w->next){
			setvar(v, newword(w->s, nil));
			run(n->b);
			trelease(imark);
		}
		freewords(list);
		break;
	case Nwhile:
		for(;;){
			run(n->a);
			if(!truestatus())
				break;
			run(n->b);
			trelease(mark);
		}
		setstatus("");
		break;
	case Nswitch:
		doswitch(n);
		break;
	case Ntwiddle:
		setstatus(matches(subject(n->a), n->a->next) ? "" : "no match");
		break;
	case Nfn:
		setfn(name(n->a), n->b);
		setstatus("");
		break;
	case Nassign:
		v = name(n->v);
		list = n->a != nil ? eval(n->a) : nil;
		if(n->b == nil){
			setvar(v, list);
			break;
		}
		d = undodepth();
		localvar(v, list);
		run(n->b);
		undo(d);
		break;
	default:
		rcerror("can't run a node of type %d", n->type);
	}
	trelease(mark);
	checkintr();
}

void
runlast(Node *n)
{
	if(n->type == Nsimple)
		simple(n, 1);
	else
		run(n);
	exits(getstatus());
}
