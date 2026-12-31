/*
 * plan9.c: what ports/cpp's stdio.h and libc.h promise Plan 9's cpp. Its
 * stderr is file descriptor 2, written as the message is made (cpp gives
 * setbuf a buffer and flushes it, which then needn't do anything).
 */
#include <u.h>
#include <libc.h>
#include <stdio.h>

#undef dirfstat

struct FILE {
	int	fd;
};

static FILE	err = {2};
FILE	*stderr = &err;

int
fprintf(FILE *f, const char *fmt, ...)
{
	va_list arg;
	int n;

	va_start(arg, fmt);
	n = vfprint(f->fd, fmt, arg);
	va_end(arg);
	return n;
}

int
fputc(int c, FILE *f)
{
	uchar b;

	b = c;
	if(write(f->fd, &b, 1) != 1)
		return EOF;
	return b;
}

int
fflush(FILE *f)
{
	USED(f);
	return 0;
}

void
setbuf(FILE *f, char *buf)
{
	USED(f);
	USED(buf);
}

int
snprintf(char *buf, usize n, const char *fmt, ...)
{
	va_list arg;
	int r;

	va_start(arg, fmt);
	r = vsnprint(buf, n, fmt, arg);
	va_end(arg);
	return r;
}

/* Plan 9's ctime, "Sat Nov 21 12:00:00 UTC 2026\n": __DATE__'s year is at 24 */
char*
ctime(long t)
{
	return asctime(gmtime(t));
}

/* Plan 9's getwd: the current directory's name, nil if there's none */
char*
getwd(char *buf, int n)
{
	int fd, r;

	if((fd = open(".", OREAD)) < 0)
		return nil;
	r = fd2path(fd, buf, n);
	close(fd);
	return r < 0 ? nil : buf;
}

char*
strncpy(char *d, const char *s, usize n)
{
	usize i;

	for(i = 0; i < n && s[i] != 0; i++)
		d[i] = s[i];
	for(; i < n; i++)
		d[i] = 0;
	return d;
}

/* C's strtok: the next token of s (nil: of the last string) between characters of sep */
char*
strtok(char *s, const char *sep)
{
	static char *last;
	char *t;

	if(s == nil)
		s = last;
	if(s == nil)
		return nil;
	while(*s != 0 && strchr(sep, *s) != nil)
		s++;
	if(*s == 0){
		last = nil;
		return nil;
	}
	t = s;
	while(*s != 0 && strchr(sep, *s) == nil)
		s++;
	if(*s != 0)
		*s++ = 0;
	last = s;
	return t;
}

long
atol(const char *s)
{
	return strtol(s, nil, 10);
}

/* Plan 9's dirfstat: a Dir the caller frees, nil if it can't be had */
Dir*
cppdirfstat(int fd)
{
	Dir *d;

	d = malloc(sizeof *d);
	if(d == nil)
		return nil;
	if(dirfstat(fd, d) < 0){
		free(d);
		return nil;
	}
	return d;
}

/*
 * cproc's driver (D18) calls cpp as a C compiler's preprocessor is called,
 * with options Plan 9's cpp doesn't have or says another way:
 *
 *	-o FILE		the output (Plan 9's: a second file name): opened here, and made the standard output
 *	-		the standard input (none is needed): left out
 *	-nostdinc	-N, and ape's headers, which the driver names first of all, left out too
 *	-isystem DIR	-I DIR, but after every -I
 *	-idirafter DIR	the same, and after those
 *	-iquote DIR	-I DIR
 *	-include FILE	read before the file (forced, in the patched include.c)
 *	-MMD -MD	a makefile's rule for what's read, but for the system's headers or with them, in
 *	-MF FILE	this, for
 *	-MT NAME	this, and with
 *	-MP		a rule with nothing in it for each header
 *	-MM		-M
 *	-std=...	nothing: there's one language here
 *
 * The rest is passed on as it is (an option's argument too, so a -D's value
 * is never taken for one of these).
 */
extern char	*depfile, *deptarget, **forced;
extern int	depsys, depphony, nforced;
int	__real_main(int, char**);

static char*
arg(char **argv, int *i)
{
	if(argv[*i+1] == nil){
		fprint(2, "cpp: %s, and then what?\n", argv[*i]);
		exits("usage");
	}
	return argv[++*i];
}

int
__wrap_main(int argc, char **argv)
{
	char **v, **sys, **after, **file, *out, *a;
	int i, n, nsys, nafter, nfile, fd, nostdinc, deps;

	v = malloc(5 * (2*argc+2) * sizeof v[0]);
	if(v == nil){
		fprint(2, "cpp: out of memory\n");
		exits("memory");
	}
	sys = v + 2*argc+2;
	after = sys + 2*argc+2;
	file = after + 2*argc+2;
	forced = file + 2*argc+2;
	nostdinc = 0;
	for(i = 1; i < argc; i++)
		if(strcmp(argv[i], "-nostdinc") == 0)
			nostdinc = 1;
	out = nil;
	deps = 0;
	n = nsys = nafter = nfile = 0;
	v[n++] = argv[0];
	if(nostdinc)
		v[n++] = "-N";
	for(i = 1; i < argc; i++){
		a = argv[i];
		if(strcmp(a, "-o") == 0)
			out = arg(argv, &i);
		else if(strcmp(a, "-") == 0 || strcmp(a, "-nostdinc") == 0 || strncmp(a, "-std=", 5) == 0)
			;
		else if(strcmp(a, "-isystem") == 0){
			sys[nsys++] = "-I";
			sys[nsys++] = arg(argv, &i);
		}else if(strcmp(a, "-idirafter") == 0){
			after[nafter++] = "-I";
			after[nafter++] = arg(argv, &i);
		}else if(strcmp(a, "-include") == 0)
			forced[nforced++] = arg(argv, &i);
		else if(strcmp(a, "-MMD") == 0 || strcmp(a, "-MD") == 0){
			deps = 1;
			depsys = a[2] == 'D';
		}else if(strcmp(a, "-MP") == 0)
			depphony = 1;
		else if(strcmp(a, "-MF") == 0)
			depfile = arg(argv, &i);
		else if(strcmp(a, "-MT") == 0)
			deptarget = arg(argv, &i);
		else if(strcmp(a, "-MM") == 0)
			v[n++] = "-M";
		else if(strcmp(a, "-I") == 0 || strcmp(a, "-iquote") == 0){
			a = arg(argv, &i);
			if(nostdinc && strcmp(a, "/sys/include/ape") == 0)
				continue;
			v[n++] = "-I";
			v[n++] = a;
		}else if(strcmp(a, "-D") == 0 || strcmp(a, "-U") == 0){
			v[n++] = a;
			v[n++] = arg(argv, &i);
		}else if(a[0] == '-')
			v[n++] = a;
		else
			file[nfile++] = a;
	}
	for(i = 0; i < nsys; i++)
		v[n++] = sys[i];
	for(i = 0; i < nafter; i++)
		v[n++] = after[i];
	for(i = 0; i < nfile; i++)
		v[n++] = file[i];
	v[n] = nil;
	if(deps && (depfile == nil || deptarget == nil)){
		fprint(2, "cpp: %s wants -MF and -MT\n", depsys ? "-MD" : "-MMD");
		exits("usage");
	}
	if(!deps)
		depfile = nil;
	if(out != nil){
		if((fd = create(out, OWRITE, 0666)) < 0){
			fprint(2, "cpp: can't create %s: %r\n", out);
			exits("create");
		}
		dup(fd, 1);
		close(fd);
	}
	return __real_main(n, v);
}
