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

void*	segattach_(int, char*, void*, usize);

/* the call's -1 as nil: no segment can be at 0 */
void*
segattach(int attr, char *class, void *va, usize len)
{
	void *v;

	v = segattach_(attr, class, va, len);
	return v == (void*)-1 ? nil : v;
}

/*
 * privalloc: a word private to each process of a program whose processes
 * share memory (RFMEM), Plan 9's; start.S keeps Nprivate of them on the
 * stack. nil when they're all given out.
 */
enum {
	Nprivate = 16,
};
extern void **_privates;
static long nprivate;

void**
privalloc(void)
{
	long i;

	i = ainc(&nprivate) - 1;
	if(i >= Nprivate)
		return nil;
	return &_privates[i];
}
