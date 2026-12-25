/*
 * lex.c: Ember's tokens, from what cpp wrote: its #line lines say where
 * each came from, and #pragma lines are passed over (docs/ember.md, "The
 * preprocessor and the headers").
 */
#include <u.h>
#include <libc.h>
#include <bio.h>
#include "ec.h"

Tok tok;
static Pos lastpos;	/* the token before tok's */
static Tok ahead;
static int haveahead;
static char *src, *end;
static Pos pos;
static int linestart;

static struct {
	char	*name;
	int	kind;
} keywords[] = {
	{"int", Kint}, {"uint", Kuint}, {"short", Kshort}, {"ushort", Kushort},
	{"byte", Kbyte}, {"sbyte", Ksbyte}, {"char", Kchar}, {"long", Klong}, {"ulong", Kulong},
	{"void", Kvoid}, {"signed", Ksigned}, {"unsigned", Kunsigned},
	{"struct", Kstruct}, {"union", Kunion}, {"enum", Kenum}, {"typedef", Ktypedef},
	{"extern", Kextern}, {"static", Kstatic}, {"const", Kconst}, {"naked", Knaked},
	{"noreturn", Knoreturn}, {"_Noreturn", Knoreturn},
	{"if", Kif}, {"else", Kelse}, {"while", Kwhile}, {"do", Kdo}, {"for", Kfor},
	{"switch", Kswitch}, {"case", Kcase}, {"default", Kdefault}, {"break", Kbreak},
	{"continue", Kcontinue}, {"return", Kreturn}, {"goto", Kgoto},
	{"sizeof", Ksizeof}, {"asm", Kasm},
	{"static_assert", Kstaticassert}, {"_Static_assert", Kstaticassert},
	{"__attribute__", Kattribute}, {"__builtin_va_list", Kvalist},
	/* C's, which Ember hasn't: named in the error */
	{"float", Knotember}, {"double", Knotember}, {"volatile", Knotember}, {"_Atomic", Knotember},
	{"_Generic", Knotember}, {"_Thread_local", Knotember}, {"inline", Knotember},
	{"register", Knotember}, {"restrict", Knotember}, {"_Bool", Knotember}, {"_Complex", Knotember},
	{"_Alignas", Knotember}, {"_Alignof", Knotember},
};

static char *punct[] = {
	[Tlparen] = "(", [Trparen] = ")", [Tlbrack] = "[", [Trbrack] = "]", [Tlbrace] = "{", [Trbrace] = "}",
	[Tsemi] = ";", [Tcomma] = ",", [Tcolon] = ":", [Tquest] = "?", [Tdot] = ".", [Tarrow] = "->", [Tellipsis] = "...",
	[Tplus] = "+", [Tminus] = "-", [Tstar] = "*", [Tslash] = "/", [Tpercent] = "%", [Tamp] = "&", [Tbar] = "|",
	[Tcaret] = "^", [Ttilde] = "~", [Tnot] = "!", [Tshl] = "<<", [Tshr] = ">>", [Tlt] = "<", [Tgt] = ">",
	[Tle] = "<=", [Tge] = ">=", [Teq] = "==", [Tne] = "!=", [Tandand] = "&&", [Toror] = "||",
	[Tinc] = "++", [Tdec] = "--", [Tassign] = "=", [Taddeq] = "+=", [Tsubeq] = "-=", [Tmuleq] = "*=",
	[Tdiveq] = "/=", [Tmodeq] = "%=", [Tandeq] = "&=", [Toreq] = "|=", [Txoreq] = "^=", [Tshleq] = "<<=",
	[Tshreq] = ">>=",
};

void
lexinit(char *file, char *text, usize n)
{
	src = text;
	end = text + n;
	pos.file = file;
	pos.line = 1;
	linestart = 1;
	haveahead = 0;
	next();
}

/* the name of a kind of token, for messages */
char*
tokname(int kind)
{
	int i;

	switch(kind){
	case Teof:
		return "the end of the file";
	case Tname:
		return "a name";
	case Tnum:
		return "a number";
	case Tstr:
		return "a string";
	}
	if(kind < Kfirst && punct[kind] != nil)
		return punct[kind];
	for(i = 0; i < (int)nelem(keywords); i++)
		if(keywords[i].kind == kind)
			return keywords[i].name;
	return "?";
}

/* #line N "file", # N "file", #pragma: the rest of the line */
static void
directive(void)
{
	char *p, *q;
	int n;

	p = src + 1;
	while(p < end && (*p == ' ' || *p == '\t'))
		p++;
	if(end - p > 4 && strncmp(p, "line", 4) == 0)
		p += 4;
	while(p < end && (*p == ' ' || *p == '\t'))
		p++;
	if(p < end && *p >= '0' && *p <= '9'){
		n = 0;
		while(p < end && *p >= '0' && *p <= '9')
			n = n*10 + *p++ - '0';
		while(p < end && (*p == ' ' || *p == '\t'))
			p++;
		if(p < end && *p == '"'){
			q = ++p;
			while(p < end && *p != '"' && *p != '\n')
				p++;
			pos.file = emalloc(p - q + 1);
			memmove(pos.file, q, p - q);
		}
		pos.line = n - 1;	/* the newline ending this line makes it n */
	}
	while(p < end && *p != '\n')
		p++;
	src = p;
}

static void
space(void)
{
	Pos start;

	for(;;){
		if(src >= end)
			return;
		if(*src == '\n'){
			pos.line++;
			linestart = 1;
			src++;
		}else if(*src == ' ' || *src == '\t' || *src == '\r' || *src == '\f' || *src == '\v')
			src++;
		else if(*src == '#' && linestart)
			directive();
		else if(*src == '/' && src+1 < end && src[1] == '/'){
			while(src < end && *src != '\n')
				src++;
		}else if(*src == '/' && src+1 < end && src[1] == '*'){
			start = pos;
			for(src += 2; src < end && !(*src == '*' && src+1 < end && src[1] == '/'); src++)
				if(*src == '\n')
					pos.line++;
			if(src >= end){
				error(start, "a comment doesn't end");
				return;
			}
			src += 2;
		}else
			return;
	}
}

static int
digitval(int c)
{
	if(c >= '0' && c <= '9')
		return c - '0';
	if(c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if(c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return 99;
}

/* a number: its value and its type, by docs/ember.md's rule */
static void
number(Tok *t)
{
	int base, u, l, big, any;
	uvlong v;
	char *p;

	p = src;
	base = 10;
	if(*p == '0' && p+1 < end && (p[1] == 'x' || p[1] == 'X')){
		base = 16;
		p += 2;
	}else if(*p == '0' && p+1 < end && (p[1] == 'b' || p[1] == 'B')){
		base = 2;
		p += 2;
	}else if(*p == '0')
		base = 8;
	v = 0;
	big = 0;
	any = 0;
	for(; p < end; p++){
		if(*p == '_')
			continue;
		if(digitval(*p) >= base)
			break;
		if(v > (~0ULL - digitval(*p)) / base)
			big = 1;
		v = v*base + digitval(*p);
		any = 1;
	}
	if(!any && base != 8)
		error(pos, "a number with no digits");
	u = l = 0;
	for(; p < end; p++){
		if((*p == 'u' || *p == 'U') && !u)
			u = 1;
		else if((*p == 'l' || *p == 'L') && l < 2)
			l++;
		else
			break;
	}
	if(p < end && (*p == '.' || *p == 'e' || *p == 'E' || *p == 'p' || *p == 'P'
	|| (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '_')){
		if(*p == '.' || ((*p == 'e' || *p == 'E') && base == 10))
			error(pos, "floating point is not in Ember");
		else
			error(pos, "a number can't have %c in it", *p);
		while(p < end && (*p == '.' || *p == '_' || digitval(*p) < 16 || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')))
			p++;
	}
	if(big)
		error(pos, "a number too big for 64 bits");
	src = p;
	t->kind = Tnum;
	t->v = v;
	if(u && l)
		t->type = &tyulong;
	else if(u)
		t->type = v <= 0xffffffffULL ? &tyuint : &tyulong;
	else if(l)
		t->type = v <= 0x7fffffffffffffffULL ? &tylong : &tyulong;
	else if(v <= 0x7fffffff)
		t->type = &tyint;
	else if(v <= 0xffffffffULL)
		t->type = &tyuint;
	else if(v <= 0x7fffffffffffffffULL)
		t->type = &tylong;
	else
		t->type = &tyulong;
}

/* one character of a string or a character constant, its escapes worked out */
static int
escape(void)
{
	int c, n, i;

	c = *src++ & 0xff;
	if(c != '\\')
		return c;
	if(src >= end)
		return '\\';
	c = *src++;
	switch(c){
	case 'n': return '\n';
	case 't': return '\t';
	case 'r': return '\r';
	case 'a': return '\a';
	case 'b': return '\b';
	case 'f': return '\f';
	case 'v': return '\v';
	case 'e': return 0x1b;
	case '\\': case '\'': case '"': case '?':
		return c;
	case 'x':
		n = 0;
		for(i = 0; src < end && digitval(*src) < 16; i++)
			n = n*16 + digitval(*src++);
		if(i == 0)
			error(pos, "\\x with no digits");
		if(n > 255)
			error(pos, "\\x%x is more than a byte", n);
		return n & 0xff;
	}
	if(c >= '0' && c <= '7'){
		n = c - '0';
		for(i = 1; i < 3 && src < end && *src >= '0' && *src <= '7'; i++)
			n = n*8 + *src++ - '0';
		if(n > 255)
			error(pos, "\\%o is more than a byte", n);
		return n & 0xff;
	}
	error(pos, "unknown escape \\%c", c);
	return c;
}

static void
string(Tok *t)
{
	Buf b;

	memset(&b, 0, sizeof b);
	src++;
	while(src < end && *src != '"' && *src != '\n')
		bputc(&b, escape());
	if(src >= end || *src != '"')
		error(pos, "a string doesn't end on its line");
	else
		src++;
	t->kind = Tstr;
	t->s = b.s != nil ? b.s : estrdup("");
	t->len = b.n;
}

static void
character(Tok *t)
{
	int c;

	src++;
	if(src >= end || *src == '\'' || *src == '\n'){
		error(pos, "an empty character constant");
		c = 0;
	}else
		c = escape();
	if(src >= end || *src != '\''){
		error(pos, "a character constant of more than one character");
		while(src < end && *src != '\'' && *src != '\n')
			src++;
	}
	if(src < end && *src == '\'')
		src++;
	t->kind = Tnum;
	t->v = c;
	t->type = &tyint;
}

/* the longest punctuator here */
static int
punctuator(void)
{
	int i, best, n, bestn;

	best = -1;
	bestn = 0;
	for(i = 0; i < Kfirst; i++){
		if(punct[i] == nil)
			continue;
		n = strlen(punct[i]);
		if(n > bestn && end - src >= n && strncmp(src, punct[i], n) == 0){
			best = i;
			bestn = n;
		}
	}
	if(best >= 0)
		src += bestn;
	return best;
}

static void
lex1(Tok *t)
{
	char *p;
	int i, k;

	memset(t, 0, sizeof *t);
again:
	space();
	t->pos = pos;
	if(src >= end){
		t->kind = Teof;
		return;
	}
	linestart = 0;
	if((*src >= 'a' && *src <= 'z') || (*src >= 'A' && *src <= 'Z') || *src == '_'){
		p = src;
		while(src < end && ((*src >= 'a' && *src <= 'z') || (*src >= 'A' && *src <= 'Z') || *src == '_' || (*src >= '0' && *src <= '9')))
			src++;
		t->s = emalloc(src - p + 1);
		memmove(t->s, p, src - p);
		t->kind = Tname;
		for(i = 0; i < (int)nelem(keywords); i++)
			if(strcmp(keywords[i].name, t->s) == 0){
				t->kind = keywords[i].kind;
				break;
			}
		if(t->kind == Tname && *src == '"' && (strcmp(t->s, "L") == 0 || strcmp(t->s, "u8") == 0 || strcmp(t->s, "u") == 0 || strcmp(t->s, "U") == 0)){
			error(pos, "wide strings are not in Ember");
			string(t);
		}
		return;
	}
	if(*src >= '0' && *src <= '9'){
		number(t);
		return;
	}
	if(*src == '.' && src+1 < end && src[1] >= '0' && src[1] <= '9'){
		error(pos, "floating point is not in Ember");
		src++;
		number(t);
		return;
	}
	if(*src == '"'){
		string(t);
		return;
	}
	if(*src == '\''){
		character(t);
		return;
	}
	k = punctuator();
	if(k < 0){
		error(pos, "a %c where Ember has nothing", *src);
		src++;
		goto again;
	}
	t->kind = k;
}

void
next(void)
{
	lastpos = tok.pos;
	if(haveahead){
		tok = ahead;
		haveahead = 0;
		return;
	}
	lex1(&tok);
}

Tok
peek(void)
{
	if(!haveahead){
		lex1(&ahead);
		haveahead = 1;
	}
	return ahead;
}

int
got(int kind)
{
	if(tok.kind != kind)
		return 0;
	next();
	return 1;
}

void
expect(int kind, char *where)
{
	Pos p;

	if(tok.kind == kind){
		next();
		return;
	}
	/* a ; that isn't there is missing from the end of what came before it */
	p = kind == Tsemi && lastpos.file != nil ? lastpos : tok.pos;
	if(where != nil)
		syntax(p, "%s expected %s", tokname(kind), where);
	syntax(p, "%s expected", tokname(kind));
}
