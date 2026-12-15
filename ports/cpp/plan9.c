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
 * cproc's driver (D18) calls cpp as a C compiler's preprocessor is called:
 * -o FILE for the output, - for the standard input, -nostdinc. Plan 9's cpp
 * takes the output as a second file name, its input from the standard input
 * when there's no file, and -N. So the output is opened here and made the
 * standard output, - is left out and -nostdinc is -N; the rest is passed on
 * as it is (an option's argument too, so a -D's value is never taken for one).
 */
int	__real_main(int, char**);

int
__wrap_main(int argc, char **argv)
{
	char **v, *out;
	int i, n, fd;

	v = malloc((argc+1) * sizeof v[0]);
	if(v == nil){
		fprint(2, "cpp: out of memory\n");
		exits("memory");
	}
	out = nil;
	n = 0;
	for(i = 0; i < argc; i++){
		if(i > 0 && strcmp(argv[i], "-o") == 0 && i+1 < argc)
			out = argv[++i];
		else if(i > 0 && strcmp(argv[i], "-") == 0)
			continue;
		else if(strcmp(argv[i], "-nostdinc") == 0)
			v[n++] = "-N";
		else{
			v[n++] = argv[i];
			if(i > 0 && i+1 < argc && (strcmp(argv[i], "-D") == 0 || strcmp(argv[i], "-U") == 0 || strcmp(argv[i], "-I") == 0))
				v[n++] = argv[++i];
		}
	}
	v[n] = nil;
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
