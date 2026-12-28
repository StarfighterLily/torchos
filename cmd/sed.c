#include <u.h>
#include <libc.h>
#include <bio.h>
#include <regexp.h>

/*
 * sed [-n] [-e script]... [-f file]... [script] [file...]: the stream
 * editor. The script is compiled into an array of commands, { } and b
 * being jumps in it, and is run once for each line: the line is the
 * pattern space, which commands change and which is printed at the end.
 * Whether a line is the last is found out only if something asks, so
 * what's typed or piped in is answered line by line.
 */

enum {
	Anone,
	Aline,
	Alast,
	Are,
};

typedef struct Addr Addr;
struct Addr {
	int	kind;
	vlong	line;
	Reprog	*re;		/* nil: the last one used */
};

typedef struct File File;
struct File {
	char	*name;
	Biobuf	*b;
	File	*next;
};

typedef struct Cmd Cmd;
struct Cmd {
	int	c;
	Addr	a1;
	Addr	a2;
	int	not;		/* ! */
	int	on;		/* in the range from a1 to a2 */
	int	to;		/* b, t, {: the command to go to */
	char	*text;		/* a c i: the text; r: the file; s: what replaces; b t: the label */
	long	ntext;
	Reprog	*re;		/* s */
	int	global;
	int	print;
	long	nth;
	File	*w;
	Rune	*from;		/* y */
	Rune	*into;
	int	nmap;
};

typedef struct Str Str;
struct Str {
	char	*s;
	usize	n;
	usize	size;
};

typedef struct Label Label;
struct Label {
	char	*name;
	int	at;
	Label	*next;
};

static Cmd *cmd;
static int ncmd, acmd;
static Label *labels;
static File *files;
static int nflag;

static Str script;
static char *sp;		/* what's left of the script to compile */

static Biobuf in, out;
static int open1;		/* in is a file being read */
static char **names;		/* files still to be read */
static int nnames;
static char *inname;
static char *ahead;		/* the next line, if it's been looked at */
static usize nahead;
static vlong lineno;
static Str space, hold, work;	/* the pattern space, the hold space */
static Reprog *lastre;
static Cmd **later;		/* a and r: for the end of the line */
static int nlater, alater;
static char *status;

static noreturn void
usage(void)
{
	fprint(2, "usage: sed [-n] [-e script] [-f file] [script] [file...]\n");
	exits("usage");
}

static noreturn void
nomem(void)
{
	sysfatal("out of memory");
}

static noreturn void
bad(char *what)
{
	int n;

	n = 1;
	for(char *p = script.s; p < sp; p++)
		if(*p == '\n')
			n++;
	fprint(2, "sed: line %d of the script: %s\n", n, what);
	exits("script");
}

/*
 * Strings that grow. There's always a 0 after the last byte.
 */
static void
add(Str *t, const char *s, usize n)
{
	char *p;
	usize size;

	if(t->n + n + 1 > t->size){
		size = 2*(t->n + n) + 64;
		if((p = realloc(t->s, size)) == nil)
			nomem();
		t->s = p;
		t->size = size;
	}
	if(n != 0)
		memmove(t->s + t->n, s, n);
	t->n += n;
	t->s[t->n] = 0;
}

static void
addc(Str *t, int c)
{
	char b;

	b = c;
	add(t, &b, 1);
}

static void
set(Str *t, const char *s, usize n)
{
	t->n = 0;
	add(t, s, n);
}

static void
swap(Str *a, Str *b)
{
	Str t;

	t = *a;
	*a = *b;
	*b = t;
}

/*
 * Compiling.
 */

static void
blanks(void)
{
	while(*sp == ' ' || *sp == '\t')
		sp++;
}

/* the delimiter at sp, any character but a newline or \ */
static Rune
delimiter(void)
{
	Rune r;

	if(*sp == 0 || *sp == '\n' || *sp == '\\')
		bad("a delimiter is wanted");
	sp += chartorune(&r, sp);
	return r;
}

/*
 * What's before the next delim, which is taken: \ stays where it is, with
 * what follows it, but \n and \t become those characters. In an
 * expression, a delim inside [ ] is one of its characters.
 */
static char*
until(Rune delim, int re)
{
	Str t;
	Rune r;
	int n, class;

	memset(&t, 0, sizeof t);
	add(&t, "", 0);
	class = 0;		/* 1: just after [ or [^ */
	for(;;){
		if(*sp == 0 || (*sp == '\n' && re))
			bad("a delimiter is missing");
		n = chartorune(&r, sp);
		if(r == delim && !class){
			sp += n;
			return t.s;
		}
		if(r == '\\' && sp[1] != 0){
			sp++;
			if(re && (*sp == 'n' || *sp == 't'))
				addc(&t, *sp == 'n' ? '\n' : '\t');
			else{
				addc(&t, '\\');
				n = chartorune(&r, sp);
				add(&t, sp, n);
				sp += n - 1;
			}
			sp++;
			if(class)
				class = 2;
			continue;
		}
		if(re && r == '[' && !class){
			addc(&t, *sp++);
			class = 1;
			if(*sp == '^')
				addc(&t, *sp++);
			continue;
		}
		if(class == 1)
			class = 2;
		else if(class == 2 && r == ']')
			class = 0;
		add(&t, sp, n);
		sp += n;
	}
}

static Reprog*
expression(Rune delim)
{
	Reprog *p;
	char *s, err[ERRMAX];

	s = until(delim, 1);
	p = nil;
	if(*s != 0 && (p = regcompnl(s)) == nil){
		err[0] = 0;
		errstr(err, sizeof err);
		bad(err);
	}
	free(s);
	return p;
}

static long
number(void)
{
	long n;

	for(n = 0; *sp >= '0' && *sp <= '9'; sp++)
		if(n < 100000000)
			n = n*10 + *sp - '0';
	return n;
}

static int
address(Addr *a)
{
	if(*sp >= '0' && *sp <= '9'){
		a->kind = Aline;
		a->line = number();
	}else if(*sp == '$'){
		sp++;
		a->kind = Alast;
	}else if(*sp == '/' || *sp == '\\'){
		if(*sp == '\\')
			sp++;
		a->kind = Are;
		a->re = expression(delimiter());
	}else
		return 0;
	blanks();
	return 1;
}

/* a word: a label, or to the line's end a file's name */
static char*
word(char *ends)
{
	char *s, *p;

	blanks();
	for(p = sp; *sp != 0 && *sp != '\n' && strchr(ends, *sp) == nil; sp++)
		;
	if((s = malloc(sp - p + 1)) == nil)
		nomem();
	memmove(s, p, sp - p);
	s[sp - p] = 0;
	return s;
}

static File*
wfile(void)
{
	File *f;
	char *name;

	name = word("");
	if(*name == 0)
		bad("w wants a file");
	for(f = files; f != nil; f = f->next)
		if(strcmp(f->name, name) == 0){
			free(name);
			return f;
		}
	if((f = malloc(sizeof *f)) == nil)
		nomem();
	f->name = name;
	if((f->b = Bopen(name, OWRITE)) == nil)
		sysfatal("%s: %r", name);
	f->next = files;
	files = f;
	return f;
}

/*
 * a, c and i's text: after a \ and a newline, or on the same line. A \
 * goes, and keeps what's after it: a newline, or blanks at the front.
 */
static void
text(Cmd *c)
{
	Str t;

	memset(&t, 0, sizeof t);
	add(&t, "", 0);
	blanks();
	if(*sp == '\\'){
		sp++;
		if(*sp == '\n')
			sp++;
	}
	for(; *sp != 0 && *sp != '\n'; sp++){
		if(*sp == '\\' && sp[1] != 0)
			sp++;
		addc(&t, *sp);
	}
	addc(&t, '\n');
	c->text = t.s;
	c->ntext = t.n;
}

static void
substitute(Cmd *c)
{
	Rune d;

	d = delimiter();
	c->re = expression(d);
	c->text = until(d, 0);
	for(;;){
		if(*sp == 'g')
			c->global = 1;
		else if(*sp == 'p')
			c->print = 1;
		else if(*sp >= '1' && *sp <= '9'){
			c->nth = number();
			continue;
		}else
			break;
		sp++;
	}
	if(*sp == 'w'){
		sp++;
		c->w = wfile();
	}
}

/* y's characters, up to d */
static Rune*
runes(Rune d, int *n)
{
	Rune *r;
	char *s, *p;

	s = until(d, 0);
	if((r = malloc((strlen(s) + 1)*sizeof *r)) == nil)
		nomem();
	*n = 0;
	for(p = s; *p != 0; (*n)++){
		if(*p == '\\' && p[1] != 0){
			p++;
			if(*p == 'n' || *p == 't'){
				r[*n] = *p++ == 'n' ? '\n' : '\t';
				continue;
			}
		}
		p += chartorune(&r[*n], p);
	}
	free(s);
	return r;
}

static void
transliterate(Cmd *c)
{
	Rune d;
	int n;

	d = delimiter();
	c->from = runes(d, &c->nmap);
	c->into = runes(d, &n);
	if(n != c->nmap)
		bad("y wants as many characters as it has");
}

static void
label(void)
{
	Label *l;

	if((l = malloc(sizeof *l)) == nil)
		nomem();
	l->name = word(" \t;");
	if(*l->name == 0)
		bad(": wants a label");
	for(Label *k = labels; k != nil; k = k->next)
		if(strcmp(k->name, l->name) == 0)
			bad("a label twice");
	l->at = ncmd;
	l->next = labels;
	labels = l;
}

static Cmd*
newcmd(void)
{
	Cmd *p;

	if(ncmd == acmd){
		acmd = 2*acmd + 16;
		if((p = realloc(cmd, acmd*sizeof *p)) == nil)
			nomem();
		cmd = p;
	}
	p = &cmd[ncmd];
	memset(p, 0, sizeof *p);
	return p;
}

/* the command's end: what may be after it is a newline, a ;, a } or a comment */
static void
ended(void)
{
	blanks();
	if(*sp == ';' || *sp == '\n')
		sp++;
	else if(*sp != 0 && *sp != '}' && *sp != '#')
		bad("more after a command");
}

static void
compile(void)
{
	Cmd *c;
	Label *l;
	int *block, nblock;

	/* no more { than bytes */
	if((block = malloc((script.n + 1)*sizeof *block)) == nil)
		nomem();
	nblock = 0;
	sp = script.s;
	for(;;){
		while(*sp == ' ' || *sp == '\t' || *sp == '\n' || *sp == ';')
			sp++;
		if(*sp == 0)
			break;
		if(*sp == '#'){
			while(*sp != 0 && *sp != '\n')
				sp++;
			continue;
		}
		c = newcmd();
		if(address(&c->a1) && *sp == ','){
			sp++;
			blanks();
			if(!address(&c->a2))
				bad("an address is wanted after the ,");
		}
		if(c->a1.kind == Aline && c->a1.line == 0)
			bad("lines are counted from 1");
		while(*sp == '!' || *sp == ' ' || *sp == '\t')
			if(*sp++ == '!')
				c->not = 1;
		c->c = *sp;
		if(*sp == 0)
			bad("an address with no command");
		sp++;
		switch(c->c){
		case '{':
			block[nblock++] = ncmd++;
			continue;
		case '}':
			if(c->a1.kind != Anone)
				bad("} has no address");
			if(nblock == 0)
				bad("} with no {");
			cmd[block[--nblock]].to = ncmd;
			break;
		case ':':
			if(c->a1.kind != Anone)
				bad(": has no address");
			label();
			break;
		case 'a':
		case 'c':
		case 'i':
			text(c);
			ncmd++;
			break;
		case 'b':
		case 't':
			c->text = word(" \t;}");
			ncmd++;
			break;
		case 'r':
			c->text = word("");
			if(*c->text == 0)
				bad("r wants a file");
			ncmd++;
			break;
		case 's':
			substitute(c);
			ncmd++;
			break;
		case 'w':
			c->w = wfile();
			ncmd++;
			break;
		case 'y':
			transliterate(c);
			ncmd++;
			break;
		default:
			if(strchr("=dDgGhHlnNpPqx", c->c) == nil)
				bad("no such command");
			ncmd++;
			break;
		}
		ended();
	}
	if(nblock != 0)
		bad("{ with no }");
	free(block);
	for(int i = 0; i < ncmd; i++){
		c = &cmd[i];
		if(c->c != 'b' && c->c != 't')
			continue;
		c->to = ncmd;
		if(*c->text == 0)
			continue;
		for(l = labels; l != nil && strcmp(l->name, c->text) != 0; l = l->next)
			;
		if(l == nil)
			sysfatal("no label %s", c->text);
		c->to = l->at;
	}
}

/*
 * Lines.
 */

/* the next line in ahead: 0 if there are no more */
static int
peek(void)
{
	while(ahead == nil){
		if(!open1){
			if(nnames == 0)
				return 0;
			inname = *names++;
			nnames--;
			Binit(&in, 0, OREAD);
			if(inname == nil)
				inname = "<stdin>";
			else if((in.fd = open(inname, OREAD)) < 0){
				fprint(2, "sed: %s: %r\n", inname);
				status = "errors";
				continue;
			}
			open1 = 1;
		}
		if(in.p == in.e)
			Bflush(&out);
		if((ahead = Brdstr(&in, '\n', 1)) != nil){
			nahead = Blinelen(&in);
			break;
		}
		if(in.eof == 0)
			sysfatal("%s: a line too long: %r", inname);
		if(in.eof < 0){
			fprint(2, "sed: error reading %s: %r\n", inname);
			status = "errors";
		}
		if(in.fd != 0)
			close(in.fd);
		open1 = 0;
	}
	return 1;
}

static void
show(void)
{
	Bwrite(&out, space.s, space.n);
	Bputc(&out, '\n');
}

/* the end of a line: what a and r said to put after it */
static void
after(void)
{
	Biobuf *b;
	char buf[1024];
	long n;

	for(int i = 0; i < nlater; i++){
		if(later[i]->c == 'a'){
			Bwrite(&out, later[i]->text, later[i]->ntext);
			continue;
		}
		/* a file that isn't there is an empty one */
		if((b = Bopen(later[i]->text, OREAD)) == nil)
			continue;
		while((n = Bread(b, buf, sizeof buf)) > 0)
			Bwrite(&out, buf, n);
		Bterm(b);
	}
	nlater = 0;
}

static void
defer(Cmd *c)
{
	Cmd **p;

	if(nlater == alater){
		alater = 2*alater + 8;
		if((p = realloc(later, alater*sizeof *p)) == nil)
			nomem();
		later = p;
	}
	later[nlater++] = c;
}

static noreturn void
quit(void)
{
	after();
	for(File *f = files; f != nil; f = f->next)
		if(Bterm(f->b) < 0){
			fprint(2, "sed: error writing %s: %r\n", f->name);
			status = "errors";
		}
	if(Bterm(&out) < 0)
		sysfatal("write error: %r");
	exits(status);
}

/* the last line's end, and the script's */
static noreturn void
finish(void)
{
	if(!nflag)
		show();
	quit();
}

/*
 * Running.
 */

/* a match at or after from; ^ is still the pattern space's start, or a line's in it */
static int
match(Reprog *re, char *from, Resub *m, int nm)
{
	int r;

	if(re == nil && (re = lastre) == nil)
		sysfatal("// with no expression before it");
	lastre = re;
	m[0].sp = from;
	m[0].ep = space.s + space.n;
	if((r = regexec(re, space.s, m, nm)) < 0)
		nomem();
	return r;
}

static int
matchaddr(Addr *a)
{
	Resub m;

	switch(a->kind){
	case Aline:
		return lineno == a->line;
	case Alast:
		return !peek();
	case Are:
		return match(a->re, space.s, &m, 1);
	}
	return 1;
}

static int
inrange(Cmd *c)
{
	if(c->a2.kind == Anone)
		return matchaddr(&c->a1);
	if(c->on){
		if(c->a2.kind == Aline){
			/* n and N may have gone past it */
			if(lineno >= c->a2.line)
				c->on = 0;
			if(lineno <= c->a2.line)
				return 1;
			return matchaddr(&c->a1);
		}
		if(matchaddr(&c->a2))
			c->on = 0;
		return 1;
	}
	if(!matchaddr(&c->a1))
		return 0;
	/* a range that ends before it begins is a line; an expression is looked for from the next on */
	c->on = c->a2.kind == Aline ? c->a2.line > lineno : c->a2.kind == Alast ? peek() : 1;
	return 1;
}

static void
replace(char *s, Resub *m)
{
	int g;

	for(; *s != 0; s++){
		g = -1;
		if(*s == '&')
			g = 0;
		else if(*s == '\\' && s[1] != 0){
			s++;
			if(*s >= '0' && *s <= '9')
				g = *s - '0';
			else if(*s == 'n' || *s == 't'){
				addc(&work, *s == 'n' ? '\n' : '\t');
				continue;
			}
		}
		if(g < 0)
			addc(&work, *s);
		else if(m[g].sp != nil)
			add(&work, m[g].sp, m[g].ep - m[g].sp);
	}
}

/* s: 1 if anything was replaced */
static int
dosub(Cmd *c)
{
	Resub m[10];
	Rune r;
	char *p, *e, *end;
	long n;
	int k, did;

	work.n = 0;
	add(&work, "", 0);
	p = space.s;
	e = space.s + space.n;
	end = nil;		/* where the last match ended */
	n = did = 0;
	while(p <= e && match(c->re, p, m, nelem(m))){
		add(&work, p, m[0].sp - p);
		p = m[0].ep;
		/* nothing, right after a match, isn't another */
		if(m[0].sp != p || p != end){
			n++;
			if(n == c->nth || (n > c->nth && (c->global || c->nth == 0))){
				replace(c->text, m);
				did = 1;
			}else
				add(&work, m[0].sp, p - m[0].sp);
			end = p;
			if(did && !c->global)
				break;
		}
		if(m[0].sp == p){
			/* and the next is looked for a character on */
			if(p == e)
				break;
			k = fullrune(p, e - p) ? chartorune(&r, p) : 1;
			add(&work, p, k);
			p += k;
		}
	}
	if(!did)
		return 0;
	if(p < e)
		add(&work, p, e - p);
	swap(&space, &work);
	return 1;
}

static void
dotrans(Cmd *c)
{
	Rune r;
	char b[UTFmax];
	int n, i;

	work.n = 0;
	add(&work, "", 0);
	for(char *p = space.s, *e = p + space.n; p < e; p += n){
		n = fullrune(p, e - p) ? chartorune(&r, p) : 1;
		if(n == 1)
			r = (uchar)*p;
		for(i = 0; i < c->nmap && (c->from[i] != r || (n == 1 && r >= Runeself)); i++)
			;
		if(i < c->nmap)
			add(&work, b, runetochar(b, &c->into[i]));
		else
			add(&work, p, n);
	}
	swap(&space, &work);
}

/* l: what can't be seen, as ed's l has it */
static void
list(void)
{
	Rune r;
	int n;

	for(char *p = space.s, *e = p + space.n; p < e; p += n){
		n = fullrune(p, e - p) ? chartorune(&r, p) : 1;
		if(n > 1){
			Bwrite(&out, p, n);
			continue;
		}
		r = (uchar)*p;
		if(r == '\t' || r == '\n' || r == '\\')
			Bprint(&out, "\\%c", r == '\t' ? 't' : r == '\n' ? 'n' : '\\');
		else if(r < ' ' || r >= 0x7F)
			Bprint(&out, "\\x%02x", r);
		else
			Bputc(&out, r);
	}
	Bprint(&out, "$\n");
}

/* the script, once: 1 if the next goes on with this pattern space (D) */
static int
run(void)
{
	Cmd *c;
	char *p;
	int did;

	did = 0;
	for(int i = 0; i < ncmd; i++){
		c = &cmd[i];
		if(inrange(c) == c->not){
			if(c->c == '{')
				i = c->to - 1;
			continue;
		}
		switch(c->c){
		case '=':
			Bprint(&out, "%lld\n", lineno);
			break;
		case 'a':
		case 'r':
			defer(c);
			break;
		case 'b':
			i = c->to - 1;
			break;
		case 'c':
			/* for a range, once, at its end */
			if(c->a2.kind == Anone || c->not || !c->on)
				Bwrite(&out, c->text, c->ntext);
			return -1;
		case 'd':
			return -1;
		case 'D':
			if((p = memchr(space.s, '\n', space.n)) == nil)
				return -1;
			p++;
			space.n -= p - space.s;
			memmove(space.s, p, space.n + 1);
			return 1;
		case 'g':
			set(&space, hold.s, hold.n);
			break;
		case 'G':
			addc(&space, '\n');
			add(&space, hold.s, hold.n);
			break;
		case 'h':
			set(&hold, space.s, space.n);
			break;
		case 'H':
			addc(&hold, '\n');
			add(&hold, space.s, space.n);
			break;
		case 'i':
			Bwrite(&out, c->text, c->ntext);
			break;
		case 'l':
			list();
			break;
		case 'n':
		case 'N':
			if(!peek())
				finish();
			if(c->c == 'n'){
				if(!nflag)
					show();
				space.n = 0;
			}else
				addc(&space, '\n');
			after();
			add(&space, ahead, nahead);
			free(ahead);
			ahead = nil;
			lineno++;
			break;
		case 'p':
			show();
			break;
		case 'P':
			p = memchr(space.s, '\n', space.n);
			Bwrite(&out, space.s, p != nil ? p - space.s : (long)space.n);
			Bputc(&out, '\n');
			break;
		case 'q':
			finish();
		case 's':
			if(!dosub(c))
				break;
			did = 1;
			if(c->print)
				show();
			if(c->w == nil)
				break;
			/* fall through */
		case 'w':
			Bwrite(c->w->b, space.s, space.n);
			Bputc(c->w->b, '\n');
			break;
		case 't':
			if(did)
				i = c->to - 1;
			did = 0;
			break;
		case 'x':
			swap(&space, &hold);
			break;
		case 'y':
			dotrans(c);
			break;
		}
	}
	return 0;
}

static void
addscript(char *s, usize n)
{
	if(script.s != nil)
		addc(&script, '\n');
	add(&script, s, n);
}

static void
scriptfile(char *name)
{
	Biobuf *b;
	Str t;
	char buf[1024];
	long n;

	if((b = Bopen(name, OREAD)) == nil)
		sysfatal("%s: %r", name);
	memset(&t, 0, sizeof t);
	add(&t, "", 0);
	while((n = Bread(b, buf, sizeof buf)) > 0)
		add(&t, buf, n);
	Bterm(b);
	if(t.n > 0 && t.s[t.n-1] == '\n')
		t.n--;
	addscript(t.s, t.n);
	free(t.s);
}

void
main(int argc, char *argv[])
{
	static char *stdin1[] = {nil};
	int r;

	ARGBEGIN{
	case 'n':
		nflag = 1;
		break;
	case 'e':
		{
			char *s = EARGF(usage());
			addscript(s, strlen(s));
		}
		break;
	case 'f':
		scriptfile(EARGF(usage()));
		break;
	default:
		usage();
	}ARGEND
	if(script.s == nil){
		if(argc == 0)
			usage();
		addscript(argv[0], strlen(argv[0]));
		argv++;
		argc--;
	}
	compile();
	names = argc > 0 ? argv : stdin1;
	nnames = argc > 0 ? argc : 1;
	Binit(&out, 1, OWRITE);
	add(&space, "", 0);
	add(&hold, "", 0);
	r = 0;
	for(;;){
		if(r <= 0){
			if(!peek())
				break;
			set(&space, ahead, nahead);
			free(ahead);
			ahead = nil;
			lineno++;
		}
		r = run();
		if(r == 0 && !nflag)
			show();
		after();
	}
	quit();
}
