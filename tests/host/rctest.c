/*
 * rctest.c: rc's functions as text (cmd/rc/text.c). A child of a shell is
 * given its functions as the text rc prints of their trees, so that text
 * must parse to the same tree. Random functions, of all the grammar has,
 * are written here as someone might type them; each is parsed, printed,
 * and what was printed parsed and printed again: the trees must be the
 * same, and the two texts.
 *
 *	rctest seed rounds
 *	rctest - <file	print the functions defined in file, one a line's command
 */
#include "rc.h"

/* what lex.c and syn.c want of the rest of rc */
int interactive, ifnot, depth;
volatile int interrupted;
char *argv0name = "rctest";

static jmp_buf failed;
static char why[ERRMAX];
static void **arena;
static int narena, maxarena;

void*
emalloc(usize n)
{
	void *p;

	if((p = calloc(1, n)) == nil)
		abort();
	return p;
}

/* each its own, for ASan to see past its end */
void*
talloc(usize n)
{
	if(narena == maxarena){
		maxarena = maxarena == 0 ? 1024 : 2*maxarena;
		if((arena = realloc(arena, maxarena * sizeof *arena)) == nil)
			abort();
	}
	return arena[narena++] = emalloc(n);
}

static void
freearena(void)
{
	while(narena > 0)
		free(arena[--narena]);
}

char*
estrdup(const char *s)
{
	return strcpy(emalloc(strlen(s) + 1), s);
}

char*
tstrdup(const char *s)
{
	return strcpy(talloc(strlen(s) + 1), s);
}

void
rcerror(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprint(why, sizeof why, fmt, ap);
	va_end(ap);
	longjmp(failed, 1);
}

void
abandon(void)
{
	rcerror("abandoned");
}

Word*
getvar(const char *name)
{
	USED(name);
	return nil;
}

char*
unglob(const char *s)
{
	char *d, *p;

	p = d = talloc(strlen(s) + 1);
	for(; *s != 0; s++)
		if(*s != GLOB)
			*p++ = *s;
	return d;
}

/* a function's definition in text: its Nfn, or nil with why set */
static Node*
parse(char *text)
{
	Node *n;
	int eof;

	if(setjmp(failed)){
		while(curio() != nil)
			popio();
		lexreset();
		return nil;
	}
	pushio(newio(-1, text, 0));
	n = parseline(&eof);
	if(n == nil || n->a == nil || n->a->next != nil || n->a->type != Nfn || n->a->b == nil)
		rcerror("not one function");
	if(parseline(&eof) != nil || !eof)
		rcerror("something after it");
	popio();
	return n->a;
}

static int
samestr(char *a, char *b)
{
	return a == b || (a != nil && b != nil && strcmp(a, b) == 0);
}

static int
same(Node *a, Node *b)
{
	for(; a != nil && b != nil; a = a->next, b = b->next){
		if(a->type == Nseq && b->type != Nseq && a->a != nil && a->a->next == nil)
			a = a->a;
		if(b->type == Nseq && a->type != Nseq && b->a != nil && b->a->next == nil)
			b = b->a;	/* >x if(a) b is a { } without the Nseq */
		if(a->type != b->type || !samestr(a->s, b->s) || a->quoted != b->quoted || a->noin != b->noin
		|| a->fd0 != b->fd0 || a->fd1 != b->fd1)
			return 0;
		if(!same(a->a, b->a) || !same(a->b, b->b) || !same(a->v, b->v) || !same(a->r, b->r))
			return 0;
	}
	return a == nil && b == nil;
}

/* the generator: g is what's written so far, heres the texts due after this line */
static u64 rng;
static char g[256*1024];
static usize ng;
static char *due[256];
static int ndue;

static int
rnd(int n)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return rng % n;
}

static void
put(char *s)
{
	usize n;

	n = strlen(s);
	if(ng + n + 1 > sizeof g)
		abort();
	memmove(g + ng, s, n + 1);
	ng += n;
}

static void
pick(char **v, int n)
{
	put(v[rnd(n)]);
}

static void
gnewline(void)
{
	int i;

	if(rnd(8) == 0)
		put(" # a comment } ' <<x");
	put("\n");
	for(i = 0; i < ndue; i++)
		put(due[i]);
	ndue = 0;
}

static void gcmd(int);

static void
gblank(void)
{
	put(rnd(6) == 0 ? "\t " : " ");
}

/* commands, ended by ; or a newline or, the last, neither */
static void
gbody(int d)
{
	int n, i;

	n = rnd(8) == 0 ? 0 : 1 + rnd(3);
	if(rnd(4) == 0)
		gnewline();
	for(i = 0; i < n; i++){
		gblank();
		gcmd(d - 1);
		switch(rnd(4)){
		case 0:
			put(" &");
			break;
		case 1:
			put(";");
			break;
		case 2:
			gnewline();
			break;
		default:
			if(i < n - 1)
				put(" ; ");
		}
	}
	gblank();
}

static void gwords(int, int);

static void
gprimary(int d)
{
	static char *plain[] = {"a", "if", "x.c", "-l", "/bin/ls", "not", "in", "~", "!", "case", "fn", "a#b", "\303\251t\303\251",
		"'a b'", "''", "'it''s'", "'if'", "'#c'", "'$x'", "'two\nlines'", "'='", "'{}'", "'^'", "a'b c'd"};
	static char *globs[] = {"*", "*.c", "?", "[a-z]*", "[^a-z]", "[^a]x*", "[~a]", "a'*'*", "'*'", "''*", "x'?'", "[", "'['a]", "*'a b'"};
	static char *names[] = {"x", "*", "1", "status", "a_b", "'a b'", "'x-y'", "$x"};

	switch(d <= 0 ? rnd(5) : rnd(9)){
	case 0: case 1:
		pick(plain, nelem(plain));
		break;
	case 2:
		pick(globs, nelem(globs));
		break;
	case 3:
		put("$");
		pick(names, nelem(names));
		if(rnd(4) == 0){
			put("(");
			gwords(0, 1);
			put(")");
		}
		break;
	case 4:
		put(rnd(2) ? "$#" : "$\"");
		pick(names, nelem(names));
		break;
	case 5:
		put("`{");
		gbody(d);
		put("}");
		break;
	case 6:
		put(rnd(2) ? "<{" : ">{");
		gbody(d);
		put("}");
		break;
	default:
		put("(");
		gwords(d - 1, 0);
		if(rnd(6) == 0)
			gnewline();
		put(")");
		break;
	}
}

static void
gword(int d)
{
	gprimary(d);
	while(rnd(5) == 0){
		put(rnd(3) ? "^" : " ^ ");
		gprimary(d);
	}
	if(rnd(12) == 0)
		put("^$x.c");	/* a free caret */
	if(rnd(20) == 0)
		put("=b");
}

static void
gwords(int d, int least)
{
	int n;

	for(n = least + rnd(3); n > 0; n--){
		gword(d);
		if(n > 1)
			gblank();
	}
}

static void
gredir(int d)
{
	static char *ops[] = {">", ">>", "<", "<>", ">[2]", ">>[3]", "<[4]", "<>[5]", ">[1]", "> ", "< "};
	static char *dups[] = {">[2=1]", ">[2=]", ">[1=2]", ">[10=3]"};
	static char *here[][2] = {
		{"<<E", "one $x\n\n E\n$x^s $$ 'E'\nE\n"},
		{"<<'E'", "$x stays\nE \nE\n"},
		{"<<[3] end", "end\n"},
		{"<<'a b'", "}\na b\n"},
		{"<<''", "to a blank line\n\n"},
	};
	int i;

	switch(rnd(5)){
	case 0:
		pick(dups, nelem(dups));
		break;
	case 1:
		if(ndue < (int)nelem(due)){
			i = rnd(nelem(here));
			put(here[i][0]);
			due[ndue++] = here[i][1];
			break;
		}
		/* fall through */
	default:
		pick(ops, nelem(ops));
		if(rnd(6) == 0)
			put(" ");
		if(d > 0 && rnd(4) == 0){
			put(rnd(2) ? " <{" : " >{");
			gbody(d);
			put("}");
		}else
			put(rnd(3) ? "file" : "$f");
		break;
	}
}

static void
gsimple(int d)
{
	static char *cmds[] = {"echo", "ls", "$cmd", "x^y", "'if'", "./a", "cat"};

	if(rnd(12) == 0){
		gredir(d);
		gblank();
	}
	pick(cmds, nelem(cmds));
	if(rnd(4) != 0){
		gblank();
		gwords(d, 1);
	}
	while(rnd(4) == 0){
		gblank();
		gredir(d);
	}
}

/* a command; after a |, one that ! @ or x= isn't the start of */
static void
gcmd1(int d, int piped)
{
	static char *pipes[] = {" | ", "|", " |[2] ", " |[2=0] ", " |[5=3] "};
	static char *vars[] = {"x=", "path=", "a1="};
	int n, k;

	if(d <= 0){
		gsimple(0);
		return;
	}
	do
		k = rnd(16);
	while(piped && (k == 7 || k == 9));
	switch(k){
	case 0:
		put("if(");
		gbody(d);
		put(") ");
		gcmd(d - 1);
		break;
	case 1:
		put("if not ");
		gcmd(d - 1);
		break;
	case 2:
		put("while(");
		gbody(d);
		put(")");
		if(rnd(3) == 0)
			gnewline();
		gcmd(d - 1);
		break;
	case 3:
		put("for(i");
		if(rnd(3) != 0){
			put(" in ");
			gwords(d - 1, 0);
		}
		put(") ");
		gcmd(d - 1);
		break;
	case 4:
		put(rnd(2) ? "switch($x){" : "switch $x {");
		gnewline();
		for(n = rnd(3); n > 0; n--){
			put("case ");
			gwords(0, 1);
			gnewline();
			gcmd(d - 1);
			gnewline();
		}
		put("}");
		break;
	case 5:
		put("{");
		gbody(d);
		put("}");
		while(rnd(3) == 0)
			gredir(d);
		break;
	case 6:
		put("~ ");
		gwords(d - 1, 1);
		break;
	case 7:
		put(rnd(2) ? "! " : "@ ");
		gcmd(d - 1);
		break;
	case 8:
		put("fn g");
		if(rnd(4) != 0){
			put(" {");
			gbody(d);
			put("}");
		}
		break;
	case 9:
		pick(vars, nelem(vars));
		if(rnd(5) != 0)
			gword(d - 1);
		if(rnd(2)){
			put(" ");
			gcmd(d - 1);
		}
		break;
	case 10: case 11:
		gsimple(d - 1);
		pick(pipes, nelem(pipes));
		gcmd1(d - 1, 1);
		break;
	case 12:
		gsimple(d - 1);
		put(rnd(2) ? " && " : " || ");
		gcmd(d - 1);
		break;
	default:
		gsimple(d);
		break;
	}
}

static void
gcmd(int d)
{
	gcmd1(d, 0);
}

static void
report(char *what, char *a, char *b)
{
	printf("wrong: %s: %s\n--- typed\n%s--- printed\n%s", what, why, a, b != nil ? b : "(nothing)\n");
	exit(1);
}

int
main(int argc, char *argv[])
{
	char *name, *text, *again;
	Node *n, *m;
	int i, rounds;

	if(argc == 2 && strcmp(argv[1], "-") == 0){
		ng = fread(g, 1, sizeof g - 1, stdin);
		if((n = parse(g)) == nil){
			printf("%s\n", why);
			return 1;
		}
		printf("%s", fntext(unglob(n->a->s), n->b));
		return 0;
	}
	if(argc != 3){
		fprintf(stderr, "usage: rctest seed rounds\n");
		return 1;
	}
	rng = 0x9E3779B97F4A7C15ULL * (atoi(argv[1]) + 1);
	rounds = atoi(argv[2]);
	for(i = 0; i < rounds; i++){
		ng = 0;
		ndue = 0;
		name = rnd(4) != 0 ? "f" : "'a b'";
		put("fn ");
		put(name);
		put(" {");
		gbody(1 + rnd(5));
		put("}");
		gnewline();
		if((n = parse(g)) == nil)
			report("what was typed", g, nil);
		text = fntext(unglob(n->a->s), n->b);
		if((m = parse(text)) == nil)
			report("what was printed", g, text);
		if(!same(n->b, m->b))
			report("another tree", g, text);
		again = fntext(unglob(m->a->s), m->b);
		if(strcmp(text, again) != 0)
			report("another text", text, again);
		freearena();
	}
	printf("rctest: %d functions, each the same when read back\n", rounds);
	return 0;
}
