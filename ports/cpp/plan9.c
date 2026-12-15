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
