#include <u.h>
#include <libc.h>

/*
 * The library's calls made of system calls (docs/abi.md, "Making a call"):
 * read and write are pread and pwrite at the file's own offset.
 */

long
read(int fd, void *buf, long n)
{
	return pread(fd, buf, n, -1LL);
}

long
write(int fd, void *buf, long n)
{
	return pwrite(fd, buf, n, -1LL);
}

int
getpid(void)
{
	return _tos->pid;
}

/* set the error string, as a failed call would */
void
werrstr(const char *fmt, ...)
{
	char buf[ERRMAX];
	va_list ap;

	va_start(ap, fmt);
	vsnprint(buf, sizeof buf, fmt, ap);
	va_end(ap);
	errstr(buf, sizeof buf);
}

/* say what went wrong, with the program's name, and end with it as the status */
void
sysfatal(const char *fmt, ...)
{
	char buf[ERRMAX];
	va_list ap;

	va_start(ap, fmt);
	vsnprint(buf, sizeof buf, fmt, ap);
	va_end(ap);
	fprint(2, "%s: %s\n", argv0 != nil ? argv0 : "program", buf);
	exits(buf);
}
