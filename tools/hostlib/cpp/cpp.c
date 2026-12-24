/*
 * cpp.c: the host's side of tools/hostlib/cpp/libc.h, Plan 9's calls that
 * cpp makes, on the host's C library. Output is the standard output's,
 * as bytes; a file is opened as bytes too.
 */
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define hopen	_open
#define hread	_read
#define hwrite	_write
#define hclose	_close
#define hdup2	_dup2
#define hfstat	_fstat64
#define hstat	struct _stat64
#define hgetcwd	_getcwd
#define Bin	_O_BINARY
/* the standard output is cpp's: bytes, not text, before its main runs */
__attribute__((constructor)) static void binary(void) { _setmode(1, _O_BINARY); }
#else
#include <unistd.h>
#define hopen	open
#define hread	read
#define hwrite	write
#define hclose	close
#define hdup2	dup2
#define hfstat	fstat
#define hstat	struct stat
#define hgetcwd	getcwd
#define Bin	0
#endif

static int	sysopen(char *name, int flags) { return hopen(name, flags|Bin, 0666); }
static long	sysread(int fd, void *b, long n) { return hread(fd, b, n); }
static long	syswrite(int fd, const void *b, long n) { return hwrite(fd, b, n); }
static int	sysclose(int fd) { return hclose(fd); }
static int	sysdup2(int a, int b) { return hdup2(a, b); }
static int	syssize(int fd, long long *n) { hstat s; if(hfstat(fd, &s) < 0) return -1; *n = s.st_size; return 0; }
static char*	syscwd(char *b, int n) { return hgetcwd(b, n); }
static long	systime(void) { return (long)time(NULL); }
static struct tm*	sysgmtime(long t) { time_t x = t; return gmtime(&x); }

#include "libc.h"

int
open(char *name, int mode)
{
	return sysopen(name, mode == 0 ? O_RDONLY : mode == 1 ? O_WRONLY : O_RDWR);
}

int
create(char *name, int mode, int perm)
{
	USED(perm);
	return sysopen(name, (mode == 0 ? O_RDONLY : mode == 1 ? O_WRONLY : O_RDWR) | O_CREAT | O_TRUNC);
}

long
read(int fd, void *b, long n)
{
	return sysread(fd, b, n);
}

long
write(int fd, void *b, long n)
{
	return syswrite(fd, b, n);
}

int
close(int fd)
{
	return sysclose(fd);
}

int
dup(int a, int b)
{
	return sysdup2(a, b) < 0 ? -1 : b;
}

void
exits(char *msg)
{
	exit(msg != nil && *msg != 0);
}

void
sysfatal(char *fmt, ...)
{
	va_list arg;

	va_start(arg, fmt);
	vfprintf(stderr, fmt, arg);
	va_end(arg);
	fputc('\n', stderr);
	exit(1);
}

long
time(long *t)
{
	long n;

	n = systime();
	if(t != nil)
		*t = n;
	return n;
}

/* Plan 9's, "Sat Nov 21 12:00:00 UTC 2026\n", as ports/cpp/plan9.c's: __DATE__'s year is at 24 */
char*
ctime(long t)
{
	static char buf[64];

	strftime(buf, sizeof buf, "%a %b %d %H:%M:%S UTC %Y\n", sysgmtime(t));
	return buf;
}

/* with / between names, as Torch's: cpp puts it in #line's string, where cproc takes \ as an escape */
char*
getwd(char *buf, int n)
{
	char *p;

	if(syscwd(buf, n) == nil)
		return nil;
	for(p = buf; *p != 0; p++)
		if(*p == '\\')
			*p = '/';
	return buf;
}

Dir*
dirfstat(int fd)
{
	Dir *d;
	vlong n;

	if(syssize(fd, &n) < 0)
		return nil;
	d = malloc(sizeof *d);
	if(d == nil)
		return nil;
	d->length = n;
	return d;
}
