#include "rc.h"

/*
 * text.c: a function's tree printed back as text, which parses to the
 * same tree: what whatis shows and /env/fn#name holds. A concatenation
 * always has its ^, a word is quoted where it must be (or was, so that it
 * stays no keyword), and redirections come after the words. A { }, `{ } or
 * ( ) with one command in it stays on a line; more have a line each.
 *
 * A here document's text goes after the line that has its <<, where the
 * lexer looks for it, so a newline is written by newline() alone, but for
 * those inside quotes.
 */

typedef struct Here Here;
struct Here {
	Node	*r;
	Here	*next;
};

static char *out;
static usize nout, maxout;
static int indent;
static Here *heres, **lasthere;

static void pcmd(Node*);
static void pword(Node*);

static void
pchar(int c)
{
	char *s;

	if(nout + 1 >= maxout){
		maxout = maxout == 0 ? 256 : 2*maxout;
		s = talloc(maxout);
		if(nout > 0)
			memmove(s, out, nout);
		out = s;
	}
	out[nout++] = c;
	out[nout] = 0;
}

static void
pstr(const char *s)
{
	while(*s != 0)
		pchar(*s++);
}

static void
newline(void)
{
	pchar('\n');
	for(; heres != nil; heres = heres->next){
		pstr(heres->r->s);
		pstr(unglob(heres->r->a->s));
		pchar('\n');
	}
	lasthere = &heres;
}

static void
tabs(int n)
{
	while(n-- > 0)
		pchar('\t');
}

/* the n characters at s, in quotes if always is set or there's one that wants them */
static void
pquote(const char *s, usize n, int always)
{
	usize i;

	for(i = 0; i < n && !always; i++)
		always = !iswordchar((uchar)s[i]) || strchr("*?[", s[i]) != nil || (i == 0 && s[i] == '#');
	if(always)
		pchar('\'');
	for(i = 0; i < n; i++){
		if(s[i] == '\'')
			pchar('\'');
		pchar(s[i]);
	}
	if(always)
		pchar('\'');
}

/* a word's text: the characters marked GLOB bare, and the ^ of [^ */
static void
ptext(const char *s, int quoted)
{
	const char *e;

	if(*s == 0 || (quoted && *s == GLOB))
		pstr("''");
	while(*s != 0){
		if(*s == GLOB){
			pchar(s[1]);
			s += 2;
			if(s[-1] == '[' && *s == '^')
				pchar(*s++);
			continue;
		}
		for(e = s; *e != 0 && *e != GLOB; e++)
			;
		pquote(s, e - s, quoted);
		s = e;
	}
}

static void
pwords(Node *n)
{
	Node *w;

	for(w = n; w != nil; w = w->next){
		if(w != n)
			pchar(' ');
		pword(w);
	}
}

/* after $, $# or $": a name, bare if it can be */
static void
pname(Node *n)
{
	char *s;

	if(n->type != Nword){
		pword(n);
		return;
	}
	for(s = n->s; isidchar((uchar)*s); s++)
		;
	if(*s == 0 && s != n->s)
		pstr(n->s);
	else
		pquote(n->s, strlen(n->s), 1);
}

/* the commands in n between open and close */
static void
pblock(char *open, Node *n, char *close, int lines)
{
	Node *c;

	pstr(open);
	if(n->type != Nseq)
		pcmd(n);
	else if(!lines && (n->a == nil || n->a->next == nil)){
		if(n->a != nil)
			pcmd(n->a);
	}else{
		newline();
		indent++;
		for(c = n->a; c != nil; c = c->next){
			tabs(indent);
			pcmd(c);
			newline();
		}
		indent--;
		tabs(indent);
	}
	pstr(close);
}

static void
pword(Node *n)
{
	switch(n->type){
	case Nword:
		ptext(n->s, n->quoted);
		break;
	case Ndollar:
		pchar('$');
		pname(n->a);
		break;
	case Ncount:
		pstr("$#");
		pname(n->a);
		break;
	case Nflat:
		pstr("$\"");
		pname(n->a);
		break;
	case Nsub:
		pchar('$');
		pname(n->a);
		pchar('(');
		pwords(n->b);
		pchar(')');
		break;
	case Nconcat:
		pword(n->a);
		if(out[nout-1] == '[')
			pchar(' ');	/* a pattern's [, not [^ */
		pchar('^');
		pword(n->b);
		break;
	case Nbq:
		pblock("`{", n->a, "}", 0);
		break;
	case Nproc:
		pblock(n->fd0 == 0 ? "<{" : ">{", n->a, "}", 0);
		break;
	case Nlist:
		pchar('(');
		pwords(n->a);
		pchar(')');
		break;
	}
}

static void
pnum(char *before, int n, char *after)
{
	char buf[16];

	snprint(buf, sizeof buf, "%d", n);
	pstr(before);
	pstr(buf);
	pstr(after);
}

static void
predirs(Node *r, int blank)
{
	static char *op[] = {[Rwrite] = ">", [Rappend] = ">>", [Rread] = "<", [Rrdwr] = "<>", [Rhere] = "<<"};
	Here *h;

	for(; r != nil; r = r->next){
		if(blank)
			pchar(' ');
		blank = 1;
		if(r->type == Rdup || r->type == Rclose){
			pnum(">[", r->fd0, "=");
			if(r->type == Rdup)
				pnum("", r->fd1, "");
			pchar(']');
			continue;
		}
		pstr(op[r->type]);
		if(r->fd0 != (r->type == Rwrite || r->type == Rappend))
			pnum("[", r->fd0, "]");
		if(r->type == Rhere){
			h = talloc(sizeof *h);
			h->r = r;
			*lasthere = h;
			lasthere = &h->next;
		}else if(r->a->type == Nproc)
			pchar(' ');	/* > >{a} is not >>{a} */
		pword(r->a);
	}
}

static int
iscase(Node *n)
{
	return n->type == Nsimple && n->a != nil && n->a->type == Nword && !n->a->quoted && strcmp(n->a->s, "case") == 0;
}

static void
pcmd(Node *n)
{
	Node *c;

	switch(n->type){
	case Nsimple:
		pwords(n->a);
		predirs(n->r, n->a != nil);
		break;
	case Nseq:
		pblock("{", n, "}", 0);
		break;
	case Nasync:
		pcmd(n->a);
		pstr(" &");
		break;
	case Nandand:
	case Noror:
		pcmd(n->a);
		pstr(n->type == Nandand ? " && " : " || ");
		pcmd(n->b);
		break;
	case Npipe:
		pcmd(n->a);
		pstr(" |");
		if(n->fd1 != 0){
			pnum("[", n->fd0, "=");
			pnum("", n->fd1, "]");
		}else if(n->fd0 != 1)
			pnum("[", n->fd0, "]");
		pchar(' ');
		pcmd(n->b);
		break;
	case Nbang:
		pstr("! ");
		pcmd(n->a);
		break;
	case Nsubshell:
		pstr("@ ");
		pcmd(n->a);
		break;
	case Nbrace:
		pblock("{", n->a, "}", 0);
		predirs(n->r, 1);
		break;
	case Nif:
	case Nwhile:
		pblock(n->type == Nif ? "if(" : "while(", n->a, ") ", 0);
		pcmd(n->b);
		break;
	case Nifnot:
		pstr("if not ");
		pcmd(n->a);
		break;
	case Nfor:
		pstr("for(");
		pword(n->v);
		if(!n->noin){
			pstr(" in ");
			pwords(n->a);
		}
		pstr(") ");
		pcmd(n->b);
		break;
	case Nswitch:
		pstr("switch ");
		pword(n->v);
		pstr(" {");
		newline();
		for(c = n->a->a; c != nil; c = c->next){
			indent += !iscase(c);
			tabs(indent);
			pcmd(c);
			newline();
			indent -= !iscase(c);
		}
		tabs(indent);
		pchar('}');
		break;
	case Ntwiddle:
		pstr("~ ");
		pwords(n->a);
		break;
	case Nfn:
		pstr("fn ");
		pword(n->a);
		if(n->b != nil)
			pblock(" {", n->b->a, "}", 1);
		break;
	case Nassign:
		pword(n->v);
		pchar('=');
		if(n->a != nil)
			pword(n->a);
		if(n->b != nil){
			pchar(' ');
			pcmd(n->b);
		}
		break;
	}
}

char*
quoteword(const char *s)
{
	out = nil;
	nout = maxout = 0;
	pquote(s, strlen(s), *s == 0);
	return out;
}

char*
fntext(const char *name, Node *body)
{
	out = nil;
	nout = maxout = 0;
	indent = 0;
	heres = nil;
	lasthere = &heres;
	pstr("fn ");
	pquote(name, strlen(name), *name == 0);
	pblock(" {", body->a, "}", 1);
	newline();
	return out;
}
