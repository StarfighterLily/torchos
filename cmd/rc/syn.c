#include "rc.h"

/*
 * syn.c: the grammar, Plan 9's rc's by recursive descent. From the
 * loosest binding to the tightest:
 *
 *	line	cmd { (; | &) cmd } newline
 *	cmd	bang { (&& | ||) bang }		newlines may follow && and ||
 *	bang	! bang | @ bang | name=word [bang] | pipe
 *	pipe	prim { |[fds] prim }		newlines may follow |
 *	prim	{ body } redir* | if(body) cmd | if not cmd | for(name [in words]) cmd
 *		| while(body) cmd | switch word { body } | ~ words | fn name [{ body }]
 *		| redir prim | simple
 *	simple	{ word | redir }
 *	word	primary { ^ primary | primary with nothing between }
 *	primary	text | $name | $name(words) | $#name | $"name | `{ body } | <{ body } | >{ body }
 *		| ( words )
 *
 * so `if(x) a | b && c` is if(x) {a | b && c}, and `x=1 a | b` gives
 * x to the whole pipeline. A body is commands separated by ; & or
 * newlines.
 */

Node*
newnode(int type)
{
	Node *n;

	n = talloc(sizeof *n);
	n->type = type;
	return n;
}

static Node*
node2(int type, Node *a, Node *b)
{
	Node *n;

	n = newnode(type);
	n->a = a;
	n->b = b;
	return n;
}

static noreturn void
syntax(Tok *t)
{
	char *near;

	switch(t->type){
	case Tword:	near = unglob(t->s); break;
	case Tnl:	near = "newline"; break;
	case Teof:	near = "end of input"; break;
	case Tsemi:	near = ";"; break;
	case Tamp:	near = "&"; break;
	case Tandand:	near = "&&"; break;
	case Toror:	near = "||"; break;
	case Tpipe:	near = "|"; break;
	case Tcaret:	near = "^"; break;
	case Tbq:	near = "`"; break;
	case Tlparen:	near = "("; break;
	case Trparen:	near = ")"; break;
	case Tlbrace:	near = "{"; break;
	case Trbrace:	near = "}"; break;
	case Teq:	near = "="; break;
	case Tredir:	near = "redirection"; break;
	case Tproc:	near = t->fd0 == 0 ? "<{" : ">{"; break;
	default:	near = "$"; break;
	}
	rcerror("syntax error near %s", near);
}

static Tok*
want(int type)
{
	Tok *t;

	t = lex();
	if(t->type != type)
		syntax(t);
	return t;
}

static void
skipnl(void)
{
	Tok *t;

	while((t = lex())->type == Tnl)
		;
	unlex(t);
}

static int
iskeyword(Tok *t, char *k)
{
	return t->type == Tword && !t->quoted && strcmp(t->s, k) == 0;
}

/* can this token start a word? */
static int
wordstart(Tok *t)
{
	switch(t->type){
	case Tword: case Tdollar: case Tcount: case Tflat: case Tbq: case Tproc: case Tlparen: case Teq:
		return 1;
	}
	return 0;
}

/* ... and join the one before it with a free caret? */
static int
joins(Tok *t)
{
	switch(t->type){
	case Tword: case Tdollar: case Tcount: case Tflat: case Tbq: case Teq:
		return t->adjacent;
	}
	return 0;
}

static Node *cmd(void);
static Node *body(int);
static Node *word(void);

/* words up to a ), newlines allowed between them, as a chain */
static Node*
words(void)
{
	Node *head, **tail, *w;
	Tok *t;

	head = nil;
	tail = &head;
	for(;;){
		t = lex();
		if(t->type == Tnl)
			continue;
		if(t->type == Trparen)
			break;
		unlex(t);
		if(!wordstart(t))
			syntax(t);
		w = word();
		*tail = w;
		tail = &w->next;
	}
	return head;
}

/* what follows $, $# or $": a name, or $name for indirection */
static Node*
dollarname(void)
{
	Tok *t;
	Node *n;

	t = lex();
	if(t->type == Tdollar){
		n = newnode(Ndollar);
		n->a = dollarname();
		return n;
	}
	if(t->type != Tword)
		syntax(t);
	n = newnode(Nword);
	n->s = t->s;
	n->quoted = 1;
	return n;
}

static Node*
primary(void)
{
	Tok *t;
	Node *n;

	t = lex();
	switch(t->type){
	case Tword:
		n = newnode(Nword);
		n->s = t->s;
		n->quoted = t->quoted;
		return n;
	case Teq:
		n = newnode(Nword);
		n->s = "=";
		n->quoted = 1;
		return n;
	case Tdollar:
		n = newnode(Ndollar);
		n->a = dollarname();
		t = peek();
		if(t->type == Tlparen && t->adjacent){
			lex();
			n->type = Nsub;
			n->b = words();
		}
		return n;
	case Tcount:
		n = newnode(Ncount);
		n->a = dollarname();
		return n;
	case Tflat:
		n = newnode(Nflat);
		n->a = dollarname();
		return n;
	case Tbq:
		want(Tlbrace);
		n = newnode(Nbq);
		n->a = body(Trbrace);
		want(Trbrace);
		return n;
	case Tproc:
		n = newnode(Nproc);
		n->fd0 = t->fd0;
		n->a = body(Trbrace);
		want(Trbrace);
		return n;
	case Tlparen:
		n = newnode(Nlist);
		n->a = words();
		return n;
	}
	syntax(t);
}

static Node*
word(void)
{
	Node *w;
	Tok *t;

	w = primary();
	for(;;){
		t = peek();
		if(t->type == Tcaret){
			lex();
			w = node2(Nconcat, w, primary());
		}else if(joins(t))
			w = node2(Nconcat, w, primary());
		else
			return w;
	}
}

static Node*
redir(void)
{
	Tok *t;
	Node *r;

	t = want(Tredir);
	r = newnode(t->rtype);
	r->fd0 = t->fd0;
	r->fd1 = t->fd1;
	if(t->rtype == Rhere){
		/* the tag, one plain word: looking past it for what might join it could read the text */
		t = want(Tword);
		r->a = newnode(Nword);
		r->a->s = t->s;
		r->a->quoted = t->quoted;
		wanthere(r);
		if(joins(peek()) || peek()->type == Tcaret)
			syntax(peek());
	}else if(t->rtype != Rdup && t->rtype != Rclose){
		if(!wordstart(peek()))
			syntax(peek());
		r->a = word();
	}
	return r;
}

/* (body) for if and while */
static Node*
paren(void)
{
	Node *n;

	want(Tlparen);
	n = body(Trparen);
	want(Trparen);
	return n;
}

static Node*
simple(void)
{
	Node *n, **wtail, **rtail, *x;
	Tok *t;

	n = newnode(Nsimple);
	wtail = &n->a;
	rtail = &n->r;
	for(;;){
		t = peek();
		if(t->type == Tredir){
			x = redir();
			*rtail = x;
			rtail = &x->next;
		}else if(wordstart(t)){
			x = word();
			*wtail = x;
			wtail = &x->next;
		}else
			break;
	}
	return n;
}

/* redirections after a { } */
static void
epilog(Node *n)
{
	Node **tail, *r;

	for(tail = &n->r; *tail != nil; tail = &(*tail)->next)
		;
	while(peek()->type == Tredir){
		r = redir();
		*tail = r;
		tail = &r->next;
	}
}

static Node*
prim(void)
{
	Node *n, *r;
	Tok *t;

	t = peek();
	switch(t->type){
	case Tlbrace:
		lex();
		n = newnode(Nbrace);
		n->a = body(Trbrace);
		want(Trbrace);
		epilog(n);
		return n;
	case Tredir:
		r = redir();
		n = prim();
		if(n == nil)
			n = newnode(Nsimple);
		if(n->type != Nsimple && n->type != Nbrace)
			n = node2(Nbrace, n, nil);
		r->next = n->r;
		n->r = r;
		return n;
	case Tword:
		if(t->quoted)
			break;
		if(strcmp(t->s, "if") == 0){
			lex();
			if(iskeyword(peek(), "not")){
				lex();
				skipnl();
				n = newnode(Nifnot);
				n->a = cmd();
				if(n->a == nil)
					syntax(peek());
				return n;
			}
			n = newnode(Nif);
			n->a = paren();
			skipnl();
			if((n->b = cmd()) == nil)
				syntax(peek());
			return n;
		}
		if(strcmp(t->s, "while") == 0){
			lex();
			n = newnode(Nwhile);
			n->a = paren();
			skipnl();
			if((n->b = cmd()) == nil)
				syntax(peek());
			return n;
		}
		if(strcmp(t->s, "for") == 0){
			lex();
			n = newnode(Nfor);
			want(Tlparen);
			n->v = word();
			if(iskeyword(peek(), "in")){
				lex();
				n->a = words();
			}else{
				want(Trparen);
				n->noin = 1;
			}
			skipnl();
			if((n->b = cmd()) == nil)
				syntax(peek());
			return n;
		}
		if(strcmp(t->s, "switch") == 0){
			lex();
			n = newnode(Nswitch);
			n->v = word();
			skipnl();
			want(Tlbrace);
			n->a = body(Trbrace);
			want(Trbrace);
			return n;
		}
		if(strcmp(t->s, "fn") == 0){
			lex();
			n = newnode(Nfn);
			n->a = word();
			if(peek()->type == Tlbrace){
				lex();
				n->b = newnode(Nbrace);
				n->b->a = body(Trbrace);
				want(Trbrace);
			}
			return n;
		}
		if(strcmp(t->s, "~") == 0){
			lex();
			n = simple();
			n->type = Ntwiddle;
			if(n->a == nil || n->r != nil)
				syntax(peek());
			return n;
		}
		break;
	}
	if(!wordstart(t))
		return nil;
	return simple();
}

static Node*
pipeline(void)
{
	Node *l, *n;
	Tok *t;

	if((l = prim()) == nil)
		return nil;
	while((t = peek())->type == Tpipe){
		lex();
		skipnl();
		n = newnode(Npipe);
		n->fd0 = t->fd0;
		n->fd1 = t->fd1;
		n->a = l;
		if((n->b = prim()) == nil)
			syntax(peek());
		l = n;
	}
	return l;
}

/* name= at the start of a command, as two tokens with nothing between */
static int
assignment(void)
{
	Tok *t, *t2;
	int ok;

	t = lex();
	ok = 0;
	if(t->type == Tword && !t->quoted && t->s[0] != 0){
		t2 = peek();
		ok = t2->type == Teq && t2->adjacent;
		for(char *p = t->s; *p != 0; p++)
			if(!isidchar((uchar)*p) || *p == '*')
				ok = 0;
	}
	unlex(t);
	return ok;
}

static int
cmdstart(Tok *t)
{
	return wordstart(t) || t->type == Tlbrace || t->type == Tredir;
}

static Node*
bang(void)
{
	Node *n;
	Tok *t;

	t = peek();
	if(iskeyword(t, "!")){
		lex();
		n = newnode(Nbang);
		if((n->a = bang()) == nil)
			syntax(peek());
		return n;
	}
	if(iskeyword(t, "@")){
		lex();
		n = newnode(Nsubshell);
		if((n->a = bang()) == nil)
			syntax(peek());
		return n;
	}
	if(assignment()){
		n = newnode(Nassign);
		n->v = primary();
		lex();		/* = */
		t = peek();
		if(joins(t) || ((t->type == Tlparen || t->type == Tproc) && t->adjacent))
			n->a = word();
		if(cmdstart(peek()))
			n->b = bang();
		return n;
	}
	return pipeline();
}

static Node*
cmd(void)
{
	Node *l, *r;
	Tok *t;

	if((l = bang()) == nil)
		return nil;
	for(;;){
		t = peek();
		if(t->type != Tandand && t->type != Toror)
			return l;
		lex();
		skipnl();
		if((r = bang()) == nil)
			syntax(peek());
		l = node2(t->type == Tandand ? Nandand : Noror, l, r);
	}
}

/*
 * Commands up to the token end (not taken), as an Nseq whose a is the
 * first command and each command's next the one after. Inside braces
 * and parentheses newlines separate commands; at the top level
 * (end Tnl) a newline ends the line.
 */
static Node*
body(int end)
{
	Node *seq, **tail, *c;
	Tok *t;

	seq = newnode(Nseq);
	tail = &seq->a;
	for(;;){
		t = peek();
		if(t->type == end || (end == Tnl && t->type == Teof))
			break;
		if(t->type == Teof)
			syntax(t);
		if(t->type == Tsemi || (t->type == Tnl && end != Tnl)){
			lex();
			continue;
		}
		if((c = cmd()) == nil)
			syntax(peek());
		t = peek();
		if(t->type == Tamp){
			lex();
			c = node2(Nasync, c, nil);
		}else if(t->type == Tsemi)
			lex();
		else if(t->type != end && !(t->type == Tnl && end != Tnl) && !(end == Tnl && t->type == Teof))
			syntax(t);
		*tail = c;
		tail = &c->next;
	}
	return seq;
}

/* the next line's commands; nil for an empty line, or at the end with *eof set */
Node*
parseline(int *eof)
{
	Node *n;
	Tok *t;

	*eof = 0;
	setprompting(0);
	t = peek();
	if(t->type == Teof){
		lex();
		*eof = 1;
		return nil;
	}
	n = body(Tnl);
	lex();		/* the newline, or the end (seen again next time) */
	if(n->a == nil)
		return nil;
	return n;
}

/* a tree for good (a function's body), from malloc */
Node*
copytree(Node *n)
{
	Node *c;

	if(n == nil)
		return nil;
	c = emalloc(sizeof *c);
	*c = *n;
	if(n->s != nil)
		c->s = estrdup(n->s);
	c->a = copytree(n->a);
	c->b = copytree(n->b);
	c->v = copytree(n->v);
	c->r = copytree(n->r);
	c->next = copytree(n->next);
	return c;
}
