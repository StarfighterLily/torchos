#include "rc.h"

/*
 * rc.c: the shell's start, its loop, memory and errors.
 *
 * rc [-i] [-c cmd] [file [arg...]]: with -c, run cmd; with a file, run
 * it with $0 the file and $* the args; otherwise read standard input, a
 * command at a time, prompting if -i is given or standard input is the
 * console. An error in a command (a syntax error, a list that can't be
 * joined) abandons it: an interactive shell goes on to the next one, any
 * other ends.
 */

int interactive;
volatile int interrupted;
int ifnot;
int depth;
char *argv0name = "rc";

static jmp_buf top;
static int toplevel;	/* top is set */

/*
 * The arena: chunks, each from malloc. A mark is where the next
 * allocation would go; releasing to it frees the chunks made since and
 * rewinds the one the mark is in.
 */
typedef struct Chunk Chunk;
struct Chunk {
	Chunk	*prev;
	usize	size;
	usize	used;
	u64	data[];
};

enum {
	Chunksize = 64*1024,
};

static Chunk *chunks;

void*
talloc(usize n)
{
	Chunk *c;
	usize size;
	void *p;

	n = (n + 7) & ~(usize)7;
	c = chunks;
	if(c == nil || c->size - c->used < n){
		size = n > Chunksize ? n : Chunksize;
		if((c = malloc(sizeof *c + size)) == nil){
			fprint(2, "rc: out of memory\n");
			exits("out of memory");
		}
		c->prev = chunks;
		c->size = size;
		c->used = 0;
		chunks = c;
	}
	p = (char*)c->data + c->used;
	c->used += n;
	memset(p, 0, n);
	return p;
}

char*
tstrdup(const char *s)
{
	char *d;

	d = talloc(strlen(s) + 1);
	strcpy(d, s);
	return d;
}

void*
tmark(void)
{
	if(chunks == nil)
		return nil;
	return (char*)chunks->data + chunks->used;
}

void
trelease(void *mark)
{
	Chunk *c;
	char *m, *d;

	m = mark;
	while((c = chunks) != nil){
		d = (char*)c->data;
		if(m != nil && m >= d && m <= d + c->size){
			c->used = m - d;
			return;
		}
		chunks = c->prev;
		free(c);
	}
}

void*
emalloc(usize n)
{
	void *p;

	if((p = malloc(n)) == nil){
		fprint(2, "rc: out of memory\n");
		exits("out of memory");
	}
	memset(p, 0, n);
	return p;
}

char*
estrdup(const char *s)
{
	char *d;

	d = emalloc(strlen(s) + 1);
	strcpy(d, s);
	return d;
}

/*
 * The undo stack: what a redirection, a local assignment or a function
 * call changed, to be put back when it ends, or when a command is
 * abandoned part way.
 */
typedef struct Undo Undo;
struct Undo {
	int	kind;
	int	fd, saved;
	Var	*var;
	Word	*val;
};

static Undo *undos;
static int nundo, maxundo;

void
pushundo(int kind, int fd, Var *var, Word *val)
{
	Undo *u;

	if(nundo == maxundo){
		maxundo = maxundo == 0 ? 32 : 2*maxundo;
		if((u = realloc(undos, maxundo * sizeof *u)) == nil){
			fprint(2, "rc: out of memory\n");
			exits("out of memory");
		}
		undos = u;
	}
	u = &undos[nundo++];
	u->kind = kind;
	u->fd = fd;
	u->saved = -1;
	u->var = var;
	u->val = val;
	if(kind == Ufd)
		u->saved = dup(fd, -1);	/* -1 if fd wasn't open: then it's closed again */
}

void
undo(int to)
{
	Undo *u;

	while(nundo > to){
		u = &undos[--nundo];
		switch(u->kind){
		case Ufd:
			if(u->saved >= 0){
				dup(u->saved, u->fd);
				close(u->saved);
			}else
				close(u->fd);
			break;
		case Uvar:
			freewords(u->var->val);
			u->var->val = u->val;
			u->var->changed = 1;
			break;
		}
	}
}

int
undodepth(void)
{
	return nundo;
}

void
setstatus(const char *s)
{
	setvarstr("status", s);
}

char*
getstatus(void)
{
	Word *w;

	w = getvar("status");
	return w != nil ? w->s : "";
}

/* true if the status is empty, or only 0s and the | between a pipeline's */
int
truestatus(void)
{
	char *s;

	for(s = getstatus(); *s != 0; s++)
		if(*s != '|' && *s != '0')
			return 0;
	return 1;
}

/* give up on this command: back to the top, or the end of a shell that isn't talking to anyone */
void
abandon(void)
{
	if(!interactive || !toplevel)
		exits(getstatus());
	longjmp(top, 1);
}

void
rcerror(const char *fmt, ...)
{
	char buf[ERRMAX];
	va_list ap;

	va_start(ap, fmt);
	vsnprint(buf, sizeof buf, fmt, ap);
	va_end(ap);
	fprint(2, "rc: %s\n", buf);
	setstatus(buf);
	abandon();
}

/* the shell takes interrupt and carries on (it stops what it was doing when it next looks); others end it */
static void
handler(void *u, char *msg)
{
	USED(u);
	if(strcmp(msg, "interrupt") == 0){
		interrupted = 1;
		noted(NCONT);
	}
	noted(NDFLT);
}

/* is fd the console? (Plan 9's isatty) */
static int
isconsole(int fd)
{
	char buf[256];
	int n;

	if(fd2path(fd, buf, sizeof buf) < 0)
		return 0;
	n = strlen(buf);
	return (n >= 9 && strcmp(buf + n - 9, "/dev/cons") == 0) || strcmp(buf, "#c/cons") == 0;
}

/* read and run commands until the input ends */
static void
loop(Io *io)
{
	Node *n;
	void *mark;
	int eof, d;

	pushio(io);
	mark = tmark();
	d = undodepth();
	if(setjmp(top)){
		/* abandoned: put back what the command changed */
		while(curio() != io)
			popio();
		undo(d);
		trelease(mark);
		lexreset();
		depth = 0;
		interrupted = 0;
	}
	toplevel = 1;
	for(;;){
		interrupted = 0;
		n = parseline(&eof);
		if(n == nil && eof)
			break;
		if(n != nil)
			run(n);
		trelease(mark);
	}
	toplevel = 0;
	popio();
}

void
main(int argc, char *argv[])
{
	char *cmd;
	Word *args;
	int fd, iflag, i;

	cmd = nil;
	iflag = 0;
	ARGBEGIN{
	case 'i':
		iflag = 1;
		break;
	case 'c':
		cmd = EARGF(fprint(2, "usage: rc [-i] [-c cmd] [file [arg...]]\n"));
		break;
	default:
		fprint(2, "usage: rc [-i] [-c cmd] [file [arg...]]\n");
		exits("usage");
	}ARGEND
	notify(handler);
	importenv();
	setvarstr("status", "");
	setvarstr("pid", smprint("%d", getpid()));
	if(getvar("prompt") == nil)
		setvar("prompt", newword("% ", newword("  ", nil)));
	if(getvar("ifs") == nil)
		setvarstr("ifs", " \t\n");
	args = nil;
	for(i = argc - 1; i >= (cmd == nil ? 1 : 0); i--)
		args = newword(argv[i], args);
	setvar("*", args);
	if(cmd != nil){
		setvarstr("0", argv0name);
		loop(newio(-1, cmd, 0));
		exits(getstatus());
	}
	if(argc > 0){
		if((fd = open(argv[0], OREAD)) < 0){
			fprint(2, "rc: %s: %r\n", argv[0]);
			exits("can't open");
		}
		setvarstr("0", argv[0]);
		loop(newio(fd, nil, 0));
		exits(getstatus());
	}
	setvarstr("0", argv0name);
	interactive = iflag || isconsole(0);
	loop(newio(0, nil, interactive));
	exits(getstatus());
}
