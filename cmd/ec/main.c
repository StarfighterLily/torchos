/*
 * ec: Ember's compiler (ec(1), docs/ember.md, D19). For each .em file it
 * runs cpp, compiles what cpp wrote to QBE's language, runs qbe, writes
 * the naked functions and the asm after QBE's assembly, and runs as;
 * then ld makes a program of the objects, as cproc does for C.
 */
#include <u.h>
#include <libc.h>
#include <bio.h>
#include "ec.h"

enum {
	Maxargs	= 256,
	Maxtmp	= 256,
};

int machine;
int nerrors;
static Pos lasterr;
static int verbose;
static char *tmps[Maxtmp];
static int ntmps;
static char *making;	/* -emit-qbe's file while it's written: taken away if ec stops */
static char *incs[Maxargs], *defs[Maxargs], *libs[Maxargs], *objs[Maxargs];
static int nincs, ndefs, nlibs, nobjs;

static void
cleanup(void)
{
	int i;

	for(i = 0; i < ntmps; i++)
		remove(tmps[i]);
	ntmps = 0;
	if(making != nil){
		if(out != nil)
			Bterm(out);
		out = nil;
		remove(making);
		making = nil;
	}
}

static noreturn void
fatal(char *fmt, ...)
{
	va_list arg;
	char *s;

	va_start(arg, fmt);
	s = vsmprint(fmt, arg);
	va_end(arg);
	fprint(2, "ec: %s\n", s);
	cleanup();
	exits(s);
}

void*
emalloc(usize n)
{
	void *p;

	p = mallocz(n, 1);
	if(p == nil)
		fatal("out of memory");
	return p;
}

char*
estrdup(char *s)
{
	char *p;

	p = strdup(s);
	if(p == nil)
		fatal("out of memory");
	return p;
}

static char*
errstatus(void)
{
	return smprint("%d error%s", nerrors, nerrors == 1 ? "" : "s");
}

/* the first error on a line is reported; after Maxerrors, ec stops */
void
error(Pos p, char *fmt, ...)
{
	va_list arg;
	char *s;

	if(p.line == lasterr.line && p.file != nil && lasterr.file != nil && strcmp(p.file, lasterr.file) == 0)
		return;
	lasterr = p;
	va_start(arg, fmt);
	s = vsmprint(fmt, arg);
	va_end(arg);
	fprint(2, "%s:%d: %s\n", p.file, p.line, s);
	free(s);
	if(++nerrors >= Maxerrors){
		fprint(2, "ec: too many errors\n");
		cleanup();
		exits(errstatus());
	}
}

/* the name without its directory and its extension */
static char*
stem(char *file, char *ext)
{
	char *p, *s, *dot;

	p = strrchr(file, '/');
	s = estrdup(p != nil ? p+1 : file);
	dot = strrchr(s, '.');
	if(dot != nil && dot != s)
		*dot = 0;
	if(ext == nil)
		return s;
	return smprint("%s%s", s, ext);
}

static char*
tmpname(char *ext)
{
	char *s;

	if(ntmps == Maxtmp)
		fatal("too many files");
	s = smprint("/tmp/ec.%d.%d%s", getpid(), ntmps, ext);
	tmps[ntmps++] = s;
	return s;
}

static char*
suffix(char *file)
{
	char *p;

	p = strrchr(file, '.');
	if(p == nil || strchr(p, '/') != nil)
		return "";
	return p;
}

/* run a pass: argv[0] is a program of /bin; 1 if it succeeded */
static int
run(char **argv)
{
	char *path;
	Waitmsg *w;
	int pid, i, ok;

	if(verbose){
		for(i = 0; argv[i] != nil; i++)
			fprint(2, "%s%s", i ? " " : "", argv[i]);
		fprint(2, "\n");
	}
	path = smprint("/bin/%s", argv[0]);
	pid = fork();
	if(pid < 0)
		fatal("can't fork: %r");
	if(pid == 0){
		exec(path, argv);
		fprint(2, "ec: can't run %s: %r\n", path);
		exits("exec");
	}
	free(path);
	while((w = wait()) != nil){
		if(w->pid == pid){
			ok = w->msg[0] == 0;
			free(w);
			return ok;
		}
		free(w);
	}
	return 0;
}

static char *machines[] = {
	[Mamd64] = "x86_64",
	[Marm64] = "arm64",
};

static int
preprocess(char *in, char *out)
{
	char *argv[Maxargs*2 + 20];
	int n, i;

	n = 0;
	argv[n++] = "cpp";
	argv[n++] = "-+";
	argv[n++] = "-D__EMBER__=3";
	argv[n++] = "-D__torch__";
	if(machine == Mamd64){
		argv[n++] = "-D__x86_64__";
		argv[n++] = "-D__amd64__";
	}else
		argv[n++] = "-D__aarch64__";
	argv[n++] = "-D__LP64__";
	for(i = 0; i < ndefs; i++)
		argv[n++] = smprint("-D%s", defs[i]);
	for(i = 0; i < nincs; i++)
		argv[n++] = smprint("-I%s", incs[i]);
	/* the machine's own headers first: cpp itself looks in $objtype's */
	argv[n++] = smprint("-I/%s/include", machines[machine]);
	argv[n++] = "-o";
	argv[n++] = out;
	argv[n++] = in;
	argv[n] = nil;
	return run(argv);
}

static void
copyout(char *file, char *out)
{
	int in, fd;
	long n;
	char buf[8192];

	in = open(file, OREAD);
	if(in < 0)
		fatal("can't open %s: %r", file);
	if(strcmp(out, "-") == 0)
		fd = 1;
	else if((fd = create(out, OWRITE, 0666)) < 0)
		fatal("can't create %s: %r", out);
	while((n = read(in, buf, sizeof buf)) > 0)
		if(write(fd, buf, n) != n)
			fatal("can't write %s: %r", out);
	close(in);
	if(fd != 1)
		close(fd);
}

/* the assembly ec writes itself (the naked functions, the asm), after QBE's */
static void
append(char *s, char *extra)
{
	int in, fd;
	long n;
	char buf[8192];

	in = open(extra, OREAD);
	if(in < 0)
		return;
	fd = open(s, OWRITE);
	if(fd < 0)
		fatal("can't open %s: %r", s);
	seek(fd, 0, 2);
	while((n = read(in, buf, sizeof buf)) > 0)
		write(fd, buf, n);
	close(fd);
	close(in);
}

enum {
	Link,
	Object,		/* -c */
	Assembly,	/* -S */
	Qbe,		/* -emit-qbe */
};

/* one file, as far as the stage: the object made, or nil */
static char*
onefile(char *file, int stage, char *out)
{
	char *i, *q, *s, *o, *extra, *sfx, *argv[10];
	int fd;

	sfx = suffix(file);
	if(strcmp(sfx, ".o") == 0)
		return file;
	if((fd = open(file, OREAD)) < 0)
		fatal("%s: %r", file);
	close(fd);
	s = nil;
	if(strcmp(sfx, ".s") == 0)
		s = file;
	else{
		if(strcmp(sfx, ".i") == 0)
			i = file;
		else{
			i = tmpname(".i");
			if(!preprocess(file, i)){
				/* cpp has said why */
				cleanup();
				exits(smprint("cpp: %s: failed", file));
			}
		}
		q = stage == Qbe ? (out != nil ? out : stem(file, ".qbe")) : tmpname(".qbe");
		extra = stage == Qbe ? nil : tmpname(".s");	/* -emit-qbe: QBE's language only */
		if(stage == Qbe && strcmp(q, "-") != 0)
			making = q;
		if(compile(file, i, q, extra) > 0){
			cleanup();
			exits(errstatus());
		}
		making = nil;
		if(stage == Qbe)
			return nil;
		s = tmpname(".s");
		argv[0] = "qbe";
		argv[1] = "-t";
		argv[2] = machine == Mamd64 ? "amd64_sysv" : "arm64";
		argv[3] = "-o";
		argv[4] = s;
		argv[5] = q;
		argv[6] = nil;
		if(!run(argv))
			fatal("qbe: %s: failed", file);
		append(s, extra);
		if(stage == Assembly){
			copyout(s, out != nil ? out : stem(file, ".s"));
			return nil;
		}
	}
	o = stage == Object ? (out != nil ? out : stem(file, ".o")) : tmpname(".o");
	argv[0] = "as";
	argv[1] = "-t";
	argv[2] = machines[machine];
	argv[3] = "-o";
	argv[4] = o;
	argv[5] = s;
	argv[6] = nil;
	if(!run(argv))
		fatal("as: %s: failed", file);
	return o;
}

static void
link(char *out)
{
	char *argv[Maxargs*3 + 10];
	int n, i;

	n = 0;
	argv[n++] = "ld";
	argv[n++] = "-o";
	argv[n++] = out;
	argv[n++] = smprint("/%s/lib/start.o", machines[machine]);
	for(i = 0; i < nobjs; i++)
		argv[n++] = objs[i];
	for(i = 0; i < nlibs; i++){
		argv[n++] = "-l";
		argv[n++] = libs[i];
	}
	argv[n++] = "-l";
	argv[n++] = "c";
	argv[n] = nil;
	if(!run(argv)){
		remove(out);
		fatal("ld: failed");
	}
}

static void
usage(void)
{
	fprint(2, "usage: ec [-S | -c | -emit-qbe] [-o out] [-t machine] [-v] [-I dir] [-D name[=value]] [-l lib]... file...\n");
	exits("usage");
}

void
main(int argc, char **argv)
{
	char *out, *files[Maxargs], *o, *a, *objtype;
	int stage, nfiles, i;

	stage = Link;
	out = nil;
	nfiles = 0;
	objtype = getenv("objtype");
	machine = objtype != nil && strcmp(objtype, "arm64") == 0 ? Marm64 : Mamd64;
	for(i = 1; i < argc; i++){
		a = argv[i];
		if(a[0] != '-' || a[1] == 0){
			if(nfiles == Maxargs)
				fatal("too many files");
			files[nfiles++] = a;
			continue;
		}
		if(strcmp(a, "-S") == 0)
			stage = Assembly;
		else if(strcmp(a, "-c") == 0)
			stage = Object;
		else if(strcmp(a, "-emit-qbe") == 0)
			stage = Qbe;
		else if(strcmp(a, "-v") == 0)
			verbose = 1;
		else if(a[1] == 'o' || a[1] == 't' || a[1] == 'I' || a[1] == 'D' || a[1] == 'l'){
			if(a[2] == 0){
				if(++i == argc)
					usage();
				o = argv[i];
			}else
				o = a+2;
			switch(a[1]){
			case 'o':
				out = o;
				break;
			case 't':
				if(strcmp(o, "x86_64") == 0 || strcmp(o, "amd64") == 0)
					machine = Mamd64;
				else if(strcmp(o, "arm64") == 0 || strcmp(o, "aarch64") == 0)
					machine = Marm64;
				else
					fatal("unknown machine %s", o);
				break;
			case 'I':
				if(nincs == Maxargs)
					fatal("too many -I");
				incs[nincs++] = o;
				break;
			case 'D':
				if(ndefs == Maxargs)
					fatal("too many -D");
				defs[ndefs++] = o;
				break;
			case 'l':
				if(nlibs == Maxargs)
					fatal("too many -l");
				libs[nlibs++] = o;
				break;
			}
		}else
			usage();
	}
	if(nfiles == 0)
		usage();
	if(out != nil && stage != Link && nfiles > 1)
		fatal("-o with more than one file");
	/* a source named without .em would be the program's name too */
	o = stage == Link ? (out != nil ? out : stem(files[0], nil)) : out;
	for(i = 0; o != nil && i < nfiles; i++)
		if(strcmp(o, files[i]) == 0)
			fatal("%s would be written over: name what's made with -o", files[i]);
	for(i = 0; i < nfiles; i++){
		o = onefile(files[i], stage, out);
		if(o != nil){
			if(nobjs == Maxargs)
				fatal("too many files");
			objs[nobjs++] = o;
		}
	}
	if(stage == Link)
		link(out != nil ? out : stem(files[0], nil));
	cleanup();
	exits(nil);
}
