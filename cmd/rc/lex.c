#include "rc.h"

/*
 * lex.c: input and tokens. Words are split at blanks and at
 * ; & | ^ $ = ` ' { } ( ) < > and newlines; 'quotes' (with '' for a
 * quote) keep anything together and may join the unquoted parts of a
 * word. # at the start of a token is a comment to the end of the line
 * (so device names are quoted: '#c'). An unquoted * ? or [ is marked
 * GLOB in the word's text, so the evaluator knows a pattern from a
 * quoted star. After $, $# or $" the next word is a name: letters,
 * digits, _ and *, or a quoted one.
 *
 * Interactive input prints $prompt(1) before the first line of a
 * command and $prompt(2) before the lines that continue it.
 */

enum {
	Bufsize	= 4096,
	Npush	= 4,
};

static Io *io;
static int doprompt = 1;	/* the next line read needs a prompt */
static int continuing;		/* ... the second one */
static int lastnl = 1;		/* the last token taken from the input ended a line */
int lexdollar;			/* the last token was $, $# or $": a name comes next */

/* tokens looked at and put back; per input, so a nested . or eval doesn't see the outer's */
static Tok *pushed[Npush];
static int npushed;

Io*
newio(int fd, char *s, int inter)
{
	Io *x;

	x = emalloc(sizeof *x);
	x->fd = fd;
	x->interactive = inter;
	if(s != nil){
		x->buf = estrdup(s);
		x->n = strlen(s);
	}else
		x->buf = emalloc(Bufsize);
	return x;
}

void
pushio(Io *x)
{
	x->prev = io;
	io = x;
	npushed = 0;
	lexdollar = 0;
}

void
popio(void)
{
	Io *x;

	x = io;
	io = x->prev;
	if(x->fd > 2)
		close(x->fd);
	free(x->buf);
	free(x);
	npushed = 0;
	lexdollar = 0;
	lastnl = 1;
}

Io*
curio(void)
{
	return io;
}

void
setprompting(int cont)
{
	continuing = cont;
}

static void
prompt(void)
{
	Word *p;

	p = getvar("prompt");
	if(p != nil && continuing && p->next != nil)
		p = p->next;
	if(p != nil)
		write(2, p->s, strlen(p->s));
	doprompt = 0;
}

/* did the last call fail because a note came? (the note may have been taken already) */
static int
wasinterrupted(void)
{
	char err[ERRMAX], keep[ERRMAX];

	err[0] = 0;
	errstr(err, sizeof err);	/* errstr swaps: err has the error now */
	strcpy(keep, err);
	errstr(keep, sizeof keep);	/* and the process has it back */
	return strcmp(err, "interrupted") == 0;
}

static int
getch(void)
{
	long n;
	int c;

	if(io->i >= io->n){
		if(io->fd < 0 || io->eof)
			return -1;
		if(io->interactive && doprompt)
			prompt();
		n = read(io->fd, io->buf, Bufsize);
		if(n < 0 && (interrupted || wasinterrupted())){
			/* ^C at the prompt: the line is gone; prompt again */
			interrupted = 0;
			doprompt = 1;
			io->i = io->n = 0;
			if(!io->interactive)
				exits("interrupt");
			abandon();
		}
		if(n <= 0){
			io->eof = 1;
			return -1;
		}
		io->n = n;
		io->i = 0;
	}
	c = (uchar)io->buf[io->i++];
	if(c == '\n')
		doprompt = 1;
	return c;
}

static void
ungetch(int c)
{
	if(c < 0)
		return;
	io->i--;
	if(c == '\n')
		doprompt = 0;
}

int
isidchar(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '*'
		|| c >= 0x80;
}

static int
iswordchar(int c)
{
	return c > 0 && strchr(" \t\n;&|^$=`'{}()<>", c) == nil;
}

/* a growing buffer for a word's text, in the arena */
typedef struct Text Text;
struct Text {
	char	*s;
	usize	n, cap;
};

static void
addc(Text *t, int c)
{
	char *ns;

	if(t->n + 1 >= t->cap){
		t->cap = t->cap == 0 ? 64 : 2*t->cap;
		ns = talloc(t->cap);
		if(t->n > 0)
			memmove(ns, t->s, t->n);
		t->s = ns;
	}
	t->s[t->n++] = c;
	t->s[t->n] = 0;
}

/* a quoted part, after its opening quote: '' is a quote */
static void
quoted(Text *t)
{
	int c;

	for(;;){
		c = getch();
		if(c < 0)
			rcerror("eof in quoted string");
		if(c == '\''){
			c = getch();
			if(c != '\''){
				ungetch(c);
				return;
			}
		}
		addc(t, c);
	}
}

/* [n], [n=m] or [n=] after a redirection or a pipe; the default fds stay if there's none */
static void
fds(Tok *t, int canclose)
{
	int c, n;

	c = getch();
	if(c != '['){
		ungetch(c);
		return;
	}
	for(n = 0; (c = getch()) >= '0' && c <= '9'; )
		n = n*10 + c - '0';
	if(n >= Nfd)
		rcerror("bad file descriptor in redirection");
	t->fd0 = n;
	if(c == '='){
		c = getch();
		if(c == ']'){
			if(!canclose)
				rcerror("syntax error in [=]");
			t->rtype = Rclose;
			return;
		}
		for(n = 0; c >= '0' && c <= '9'; c = getch())
			n = n*10 + c - '0';
		if(n >= Nfd)
			rcerror("bad file descriptor in redirection");
		t->fd1 = n;
		if(canclose)
			t->rtype = Rdup;
	}
	if(c != ']')
		rcerror("syntax error in [ ]");
}

static Tok*
lex1(void)
{
	Text text;
	Tok *t;
	int c, c2, adjacent, dollar;

	t = talloc(sizeof *t);
	dollar = lexdollar;
	lexdollar = 0;
	adjacent = !lastnl;
	for(;;){
		c = getch();
		if(c != ' ' && c != '\t')
			break;
		adjacent = 0;
	}
	t->adjacent = adjacent;
	lastnl = 0;
	if(c == '#' && !dollar){
		while((c = getch()) >= 0 && c != '\n')
			;
	}
	memset(&text, 0, sizeof text);
	if(dollar && (isidchar(c) || c == '\'')){
		/* a variable's name: letters and the like, or all of it quoted ($'a b') */
		if(c == '\'')
			quoted(&text);
		else{
			while(isidchar(c)){
				addc(&text, c);
				c = getch();
			}
			ungetch(c);
		}
		t->type = Tword;
		t->s = text.s != nil ? text.s : tstrdup("");
		return t;
	}
	switch(c){
	case -1:
		t->type = Teof;
		lastnl = 1;
		return t;
	case '\n':
		t->type = Tnl;
		lastnl = 1;
		return t;
	case ';':
		t->type = Tsemi;
		return t;
	case '&':
		if((c2 = getch()) == '&'){
			t->type = Tandand;
			return t;
		}
		ungetch(c2);
		t->type = Tamp;
		return t;
	case '|':
		if((c2 = getch()) == '|'){
			t->type = Toror;
			return t;
		}
		ungetch(c2);
		t->type = Tpipe;
		t->fd0 = 1;
		t->fd1 = 0;
		fds(t, 0);
		return t;
	case '^':
		t->type = Tcaret;
		return t;
	case '`':
		t->type = Tbq;
		return t;
	case '$':
		c2 = getch();
		if(c2 == '#')
			t->type = Tcount;
		else if(c2 == '"')
			t->type = Tflat;
		else{
			ungetch(c2);
			t->type = Tdollar;
		}
		lexdollar = 1;
		return t;
	case '(':
		t->type = Tlparen;
		return t;
	case ')':
		t->type = Trparen;
		return t;
	case '{':
		t->type = Tlbrace;
		return t;
	case '}':
		t->type = Trbrace;
		return t;
	case '=':
		t->type = Teq;
		return t;
	case '>':
		t->type = Tredir;
		t->fd0 = 1;
		if((c2 = getch()) == '>')
			t->rtype = Rappend;
		else{
			ungetch(c2);
			t->rtype = Rwrite;
		}
		fds(t, 1);
		return t;
	case '<':
		t->type = Tredir;
		t->fd0 = 0;
		if((c2 = getch()) == '>')
			t->rtype = Rrdwr;
		else if(c2 == '{')
			rcerror("<{...} is not here yet");
		else{
			ungetch(c2);
			t->rtype = Rread;
		}
		fds(t, 0);
		return t;
	}
	/* a word: unquoted and quoted parts with nothing between them */
	for(;;){
		if(c == '\''){
			t->quoted = 1;
			quoted(&text);
		}else if(iswordchar(c)){
			if(c == '*' || c == '?' || c == '[')
				addc(&text, GLOB);
			addc(&text, c);
		}else
			break;
		c = getch();
	}
	ungetch(c);
	if(text.s == nil)
		text.s = tstrdup("");	/* '' */
	t->type = Tword;
	t->s = text.s;
	return t;
}

Tok*
lex(void)
{
	Tok *t;

	if(npushed > 0)
		return pushed[--npushed];
	t = lex1();
	if(t->type != Tnl && t->type != Teof)
		continuing = 1;
	return t;
}

Tok*
peek(void)
{
	Tok *t;

	t = lex();
	unlex(t);
	return t;
}

void
unlex(Tok *t)
{
	if(npushed >= Npush)
		rcerror("too many tokens put back");
	pushed[npushed++] = t;
}

/* after an error: forget what was looked ahead at, and the rest of the line read so far */
void
lexreset(void)
{
	npushed = 0;
	lexdollar = 0;
	if(io != nil && !lastnl)
		while(io->i < io->n)
			if(io->buf[io->i++] == '\n')
				break;
	lastnl = 1;
	doprompt = 1;
}
