/*
 * prog.c: the host's side of tools/hostlib/prog.h. Exits 0 for success,
 * 1 for any other status, 3 for a usage message.
 */
#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#define hopen	_open
#define hread	_read
#define hwrite	_write
#define hclose	_close
#define hseek	_lseeki64
#define Bin	_O_BINARY
#else
#include <unistd.h>
#define hopen	open
#define hread	read
#define hwrite	write
#define hclose	close
#define hseek	lseek
#define Bin	0
#endif
#include <errno.h>
#include <stdio.h>
#include <time.h>

static int	sysopen(char *name, int flags) { return hopen(name, flags|Bin, 0666); }
static long	sysread(int fd, void *b, long n) { return hread(fd, b, n); }
static long	syswrite(int fd, const void *b, long n) { return hwrite(fd, b, n); }
static int	sysclose(int fd) { return hclose(fd); }
static long long	sysseek(int fd, long long o, int w) { return hseek(fd, o, w); }
static int	sysstat(char *name, long long *size, int *dir) { struct stat s; if(stat(name, &s) < 0) return -1; *size = s.st_size; *dir = (s.st_mode & S_IFDIR) != 0; return 0; }
static int	sysfstat(int fd, long long *size, int *dir) { struct stat s; if(fstat(fd, &s) < 0) return -1; *size = (s.st_mode & S_IFMT) == S_IFREG ? s.st_size : 0; *dir = (s.st_mode & S_IFMT) == S_IFDIR; return 0; }
static int	sysremove(char *name) { return remove(name); }
static long long	systime(void) { return time(NULL); }
static struct tm*	sysgmtime(long long t) { time_t s = t; return gmtime(&s); }
static int	sysflags(int mode, int make) { return (mode == 0 ? O_RDONLY : mode == 1 ? O_WRONLY : O_RDWR) | (make ? O_CREAT|O_TRUNC : 0); }

#include "prog.h"
#undef main
#include <string.h>

enum { Randomfd = 1<<20 };	/* /dev/random's, which not every host has */

int	progmain(int, char**);

static int
failed(void)
{
	werrstr("%s", errno == ENOENT ? "file does not exist" : strerror(errno));
	return -1;
}

int
open(char *name, int mode)
{
	int fd;

	if(strcmp(name, "/dev/random") == 0)
		return Randomfd;
	fd = sysopen(name, sysflags(mode, 0));
	return fd < 0 ? failed() : fd;
}

int
create(char *name, int mode, u32 perm)
{
	int fd;

	USED(perm);
	fd = sysopen(name, sysflags(mode, 1));
	return fd < 0 ? failed() : fd;
}

long
read(int fd, void *b, long n)
{
	if(fd == Randomfd){	/* for tests: not random enough for anything else */
		for(long i = 0; i < n; i++)
			((uchar*)b)[i] = rand() >> 4;
		return n;
	}
	n = sysread(fd, b, n);
	return n < 0 ? failed() : n;
}

long
write(int fd, void *b, long n)
{
	n = syswrite(fd, b, n);
	return n < 0 ? failed() : n;
}

int
close(int fd)
{
	return fd == Randomfd ? 0 : sysclose(fd);
}

vlong
seek(int fd, vlong off, int whence)
{
	return sysseek(fd, off, whence);
}

long
pread(int fd, void *b, long n, vlong off)
{
	return seek(fd, off, 0) < 0 ? failed() : read(fd, b, n);
}

/*
 * PROG_WRITES=n in the environment stops the program at its n'th write,
 * half of it made: what a machine stopped there would leave.
 */
long
pwrite(int fd, void *b, long n, vlong off)
{
	static int left = -1;
	char *s;

	if(left < 0)
		left = (s = getenv("PROG_WRITES")) != nil ? atoi(s) : 0;
	if(seek(fd, off, 0) < 0)
		return failed();
	if(left > 0 && --left == 0){
		write(fd, b, n/2);
		exit(9);
	}
	return write(fd, b, n);
}

/* what's written is the file's already, for whoever reads it next */
int
fsync(int fd)
{
	USED(fd);
	return 0;
}

int
tokenize(char *s, char **f, int max)
{
	int n;

	for(n = 0; n < max; n++){
		s += strspn(s, " \t\n");
		if(*s == 0)
			break;
		f[n] = s;
		s += strcspn(s, " \t\n");
		if(*s != 0)
			*s++ = 0;
	}
	return n;
}

void
exits(char *msg)
{
	exit(msg == nil || *msg == 0 ? 0 : strcmp(msg, "usage") == 0 ? 3 : 1);
}

/* the host's, with %r the error string put in first */
int
vsnprint(char *buf, int n, const char *fmt, va_list arg)
{
	char f[1024], err[ERRMAX], *d;
	int k;

	err[0] = 0;
	d = f;
	for(; *fmt != 0; fmt++){
		if(fmt[0] == '%' && fmt[1] == 'r'){
			errstr(err, sizeof err);
			for(char *s = err; *s != 0; s++)
				if((*d++ = *s) == '%')
					*d++ = '%';
			errstr(err, sizeof err);
			fmt++;
		}else if(fmt[0] == '%' && fmt[1] == '%'){
			*d++ = *fmt++;
			*d++ = *fmt;
		}else
			*d++ = *fmt;
	}
	*d = 0;
	k = vsnprintf(buf, n, f, arg);
	return k < n ? k : n-1;
}

char*
vsmprint(const char *fmt, va_list arg)
{
	char *s;

	if((s = malloc(65536)) == nil)
		return nil;
	vsnprint(s, 65536, fmt, arg);
	return realloc(s, strlen(s) + 1);
}

int
snprint(char *buf, int n, const char *fmt, ...)
{
	va_list a;
	int k;

	va_start(a, fmt);
	k = vsnprint(buf, n, fmt, a);
	va_end(a);
	return k;
}

char*
smprint(const char *fmt, ...)
{
	va_list a;
	char *s;

	va_start(a, fmt);
	s = vsmprint(fmt, a);
	va_end(a);
	return s;
}

int
fprint(int fd, const char *fmt, ...)
{
	va_list a;
	char *s;
	int n;

	va_start(a, fmt);
	s = vsmprint(fmt, a);
	va_end(a);
	n = write(fd, s, strlen(s));
	free(s);
	return n;
}

int
print(const char *fmt, ...)
{
	va_list a;
	char *s;
	int n;

	va_start(a, fmt);
	s = vsmprint(fmt, a);
	va_end(a);
	n = write(1, s, strlen(s));
	free(s);
	return n;
}

void
sysfatal(const char *fmt, ...)
{
	va_list a;
	char *s;

	va_start(a, fmt);
	s = vsmprint(fmt, a);
	va_end(a);
	write(2, s, strlen(s));
	write(2, "\n", 1);
	exits("fatal");
}

char*
strdup(const char *s)
{
	char *t;

	if((t = malloc(strlen(s) + 1)) != nil)
		strcpy(t, s);
	return t;
}

int
dirstat(char *name, Dir *d)
{
	long long size;
	int dir;

	memset(d, 0, sizeof *d);
	if(sysstat(name, &size, &dir) < 0)
		return failed();
	d->mode = dir ? DMDIR|0777 : 0666;
	d->length = size;
	return 0;
}

int
dirfstat(int fd, Dir *d)
{
	long long size;
	int dir;

	memset(d, 0, sizeof *d);
	if(sysfstat(fd, &size, &dir) < 0)
		return failed();
	d->mode = dir ? DMDIR|0777 : 0666;
	d->length = size;
	return 0;
}

long
dirread(int fd, Dir **d)
{
	USED(fd);
	*d = nil;
	werrstr("no directories on the host");
	return -1;
}

int
notify(void (*f)(void*, char*))
{
	USED(f);
	return 0;
}

int
noted(int how)
{
	USED(how);
	return -1;
}

int
fork(void)
{
	werrstr("no fork on the host");
	return -1;
}

int
exec(char *name, char **argv)
{
	USED(name);
	USED(argv);
	return -1;
}

int
waitpid(void)
{
	return -1;
}

Waitmsg*
wait(void)
{
	return nil;
}

int
sleep(long ms)
{
	USED(ms);
	werrstr("no sleep on the host");
	return -1;
}

/* a long is 32 bits here on Windows: enough until 2038 */
long
time(long *t)
{
	long s;

	s = systime();
	if(t != nil)
		*t = s;
	return s;
}

Tm*
gmtime(vlong s)
{
	static Tm tm;
	struct tm *t;

	if((t = sysgmtime(s)) == nil)
		return nil;
	tm = (Tm){t->tm_sec, t->tm_min, t->tm_hour, t->tm_mday, t->tm_mon, t->tm_year + 1900, t->tm_wday, t->tm_yday};
	return &tm;
}

int
getpid(void)
{
	return 1;
}

int
remove(char *name)
{
	return sysremove(name) < 0 ? failed() : 0;
}

int
main(int argc, char **argv)
{
#ifdef _WIN32
	_setmode(0, _O_BINARY);
	_setmode(1, _O_BINARY);
#endif
	return progmain(argc, argv);
}
