/*
 * make: what's out of date made again, by a makefile's rules (make(1),
 * docs/design.md D21). The makefile's language is GNU make's as far as
 * Torch's own Makefile uses it, and what isn't here is an error, not
 * passed over; the recipes are rc's.
 */
#include <u.h>
#include <libc.h>
#include "make.h"

int	aflag;		/* -B: everything is out of date */
int	iflag;
int	kflag;
int	nflag;
int	sflag;
int	njobs = 1;

static char	*file;
static List	goals;
static List	settings;	/* VAR=value, as given */

/* what a makefile finds set, unless it or the environment says otherwise */
static char defaults[] =
	"CC = cproc\n"
	"AS = as\n"
	"AR = ar\n"
	"LD = ld\n"
	"EC = ec\n"
	"ARFLAGS = rcs\n"
	"RM = rm -f\n"
	"OS = torch\n";

/* the rules a small program needs no makefile's for */
static char rules[] =
	"%.o: %.c\n"
	"\t$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<\n"
	"%.o: %.S\n"
	"\t$(CC) $(CPPFLAGS) $(ASFLAGS) -c -o $@ $<\n"
	"%.o: %.s\n"
	"\t$(AS) $(ASFLAGS) -o $@ $<\n"
	"%.o: %.em\n"
	"\t$(EC) $(EFLAGS) -c -o $@ $<\n"
	"%: %.o\n"
	"\t$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)\n"
	"%: %.c\n"
	"\t$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)\n"
	"%: %.em\n"
	"\t$(EC) $(EFLAGS) -o $@ $^ $(LDLIBS)\n";

/* no file is left half made by what was running */
static noreturn void
stop(char *status)
{
	static int stopped;

	if(!stopped){
		stopped = 1;
		rundown();
	}
	exits(status);
}

static void
vsay(Pos p, char *what, const char *fmt, va_list a)
{
	char *s, *where;

	where = nil;
	s = vsmprint(fmt, a);
	if(p.file != nil)
		where = smprint("%s:%d: ", p.file, p.line);
	fprint(2, "make: %s%s%s\n", where != nil ? where : "", what, s != nil ? s : "out of memory");
	free(s);
	free(where);
}

void
fatal(const char *fmt, ...)
{
	va_list a;

	va_start(a, fmt);
	vsay((Pos){nil, 0}, "", fmt, a);
	va_end(a);
	stop("error");
}

void
fatalat(Pos p, const char *fmt, ...)
{
	va_list a;

	va_start(a, fmt);
	vsay(p, "", fmt, a);
	va_end(a);
	stop("error");
}

void
warn(Pos p, const char *fmt, ...)
{
	va_list a;

	va_start(a, fmt);
	vsay(p, "warning: ", fmt, a);
	va_end(a);
}

static noreturn void
usage(void)
{
	fprint(2, "usage: make [-Bikns] [-j [jobs]] [-C dir] [-f makefile] [var=value ...] [target ...]\n");
	exits("usage");
}

static int
isdigits(char *s)
{
	if(*s == 0)
		return 0;
	for(; *s != 0; s++)
		if(*s < '0' || *s > '9')
			return 0;
	return 1;
}

/* a goal, or VAR=value (VAR:=value too) */
static void
argument(char *s)
{
	char *e;

	if((e = strchr(s, '=')) == nil || e == s)
		listadd(&goals, s);
	else
		listadd(&settings, s);
}

static void
options(int argc, char **argv)
{
	char *dir;

	for(;;){
		ARGBEGIN{
		case 'B':
			aflag = 1;
			break;
		case 'C':
			dir = EARGF(usage());
			if(oschdir(dir) < 0)
				fatal("can't go to %s: %r", dir);
			break;
		case 'f':
			file = EARGF(usage());
			break;
		case 'i':
			iflag = 1;
			break;
		case 'j':
			if(*_args != 0 ? isdigits(_args) : argv[1] != nil && isdigits(argv[1])){
				njobs = atoi(EARGF(usage()));
				if(njobs < 1 || njobs > 256)
					fatal("-j %d: from 1 to 256", njobs);
			}else
				njobs = oscpus();
			break;
		case 'k':
			kflag = 1;
			break;
		case 'n':
			nflag = 1;
			break;
		case 's':
			sflag = 1;
			break;
		default:
			usage();
		}ARGEND
		if(argc <= 0)
			return;
		argument(argv[0]);
	}
}

/* what this make was told, for one a recipe runs: MAKEFLAGS, in rc's quotes */
static void
passon(void)
{
	Buf b;
	char *s;
	int i;

	b = (Buf){nil, 0, 0};
	bufc(&b, '-');
	if(aflag)
		bufc(&b, 'B');
	if(iflag)
		bufc(&b, 'i');
	if(kflag)
		bufc(&b, 'k');
	if(nflag)
		bufc(&b, 'n');
	if(sflag)
		bufc(&b, 's');
	if(b.n == 1)
		b.n = 0;
	for(i = 0; i < settings.n; i++){
		if(b.n > 0)
			bufc(&b, ' ');
		bufc(&b, '\'');
		for(s = settings.w[i]; *s != 0; s++){
			if(*s == '\'')
				bufc(&b, '\'');
			bufc(&b, *s);
		}
		bufc(&b, '\'');
	}
	osputenv("MAKEFLAGS", b.n > 0 ? bufstr(&b) : "");
	free(b.s);
}

/* and what this one was, by the make that ran it */
static void
passed(void)
{
	char *s, **argv;
	int n, max;

	if((s = osgetenv("MAKEFLAGS")) == nil)
		return;
	max = strlen(s)/2 + 2;
	argv = emalloc((max + 2) * sizeof argv[0]);
	argv[0] = "make";
	n = tokenize(s, argv + 1, max);
	argv[n+1] = nil;
	options(n + 1, argv);
}

static void
set(char *s)
{
	char *e;
	int op;

	s = estrdup(s);
	e = strchr(s, '=');
	op = '=';
	if(e > s && e[-1] == ':'){
		op = ':';
		e[-1] = 0;
	}
	*e = 0;
	setvar(s, e + 1, op, Ocmd);
	free(s);
}

static void
setall(void)
{
	Buf b;
	char *cwd;
	int i;

	for(i = 0; i < settings.n; i++)
		set(settings.w[i]);
	readtext("(make's own)", defaults, 1);
	setvar("MAKE", "make", ':', Odefault);
	cwd = oscwd();
	setvar("CURDIR", cwd, ':', Odefault);
	free(cwd);
	b = (Buf){nil, 0, 0};
	for(i = 0; i < goals.n; i++)
		bufword(&b, goals.w[i], strlen(goals.w[i]));
	setvar("MAKECMDGOALS", bufstr(&b), ':', Odefault);
	free(b.s);
}

static void
readfiles(void)
{
	File f;

	if(file == nil){
		file = "makefile";
		if(osstat(file, &f) < 0 || !f.exists)
			file = "Makefile";
		if(osstat(file, &f) < 0 || !f.exists)
			file = nil;	/* a goal or two may need none */
	}
	if(file != nil)
		readmakefile(file, 1);
	else if(goals.n == 0)
		fatal("no makefile here, and nothing said to make");
	readtext("(make's own)", rules, 1);
}

int
main(int argc, char **argv)
{
	Node *n;
	int i, failed;

	osinit();
	passed();
	options(argc, argv);
	setall();
	readfiles();
	if(goals.n == 0){
		if(firstgoal == nil)
			fatal("%s has nothing to make", file);
		listadd(&goals, firstgoal);
	}
	exportall();
	passon();
	for(i = 0; i < goals.n; i++)
		visit(node(goals.w[i]), nil);
	failed = runall();
	if(osinterrupted())
		exits("interrupted");
	if(failed)
		exits("errors");
	for(i = 0; i < goals.n; i++){
		n = node(goals.w[i]);
		if(!sflag && !n->changed)
			print("make: %s is up to date\n", n->name);
		else if(!sflag && !n->ran && n->phony){
			for(int k = 0; k < norder && !n->ran; k++)
				n->ran = order[k]->ran;
			if(!n->ran)
				print("make: nothing to do for %s\n", n->name);
		}
	}
	exits(nil);
}
