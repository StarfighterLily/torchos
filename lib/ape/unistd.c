/*
 * unistd.c: POSIX's file and process calls, over Torch's (sys9.h).
 *
 * Each call is libc's with errno set from the error string when it fails.
 * open: O_CREAT is create when the file isn't there (Torch's create
 * truncates one that is), O_EXCL create's OEXCL. O_APPEND is kept per
 * descriptor and each write seeks to the end first, since a Torch file
 * appends only if its mode says so. FD_CLOEXEC set by fcntl is kept the
 * same way, and exec closes those descriptors first (a Torch descriptor's
 * close-on-exec is fixed at open: O_CLOEXEC is the kernel's own). stat
 * is the 9P record in POSIX's
 * words: a qid's path is the inode number, everything is the owner's.
 * exec looks in /bin for a name without a slash, as rc does.
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <dirent.h>
#include <signal.h>
#include "sys9.h"

enum {
	Nappend	= 256,	/* descriptors whose O_APPEND or FD_CLOEXEC is remembered */
};
static unsigned char	appends[Nappend/8];
static unsigned char	cloexecs[Nappend/8];

int
_isappend(int fd)
{
	return fd >= 0 && fd < Nappend && (appends[fd/8] & 1<<(fd%8)) != 0;
}

void
_setappend(int fd, int on)
{
	if(fd < 0 || fd >= Nappend)
		return;
	if(on)
		appends[fd/8] |= 1<<(fd%8);
	else
		appends[fd/8] &= ~(1<<(fd%8));
}

static int
iscloexec(int fd)
{
	return fd >= 0 && fd < Nappend && (cloexecs[fd/8] & 1<<(fd%8)) != 0;
}

static void
setcloexec(int fd, int on)
{
	if(fd < 0 || fd >= Nappend)
		return;
	if(on)
		cloexecs[fd/8] |= 1<<(fd%8);
	else
		cloexecs[fd/8] &= ~(1<<(fd%8));
}

int
open(const char *path, int flags, ...)
{
	va_list arg;
	mode_t mode;
	int fd, m;

	mode = 0;
	if(flags & O_CREAT){
		va_start(arg, flags);
		mode = va_arg(arg, mode_t);
		va_end(arg);
	}
	m = flags & (O_ACCMODE|O_TRUNC|O_CLOEXEC);
	fd = -1;
	if(flags & O_CREAT){
		if(flags & O_EXCL)
			fd = _CREATE(path, m|_OEXCL, mode & 0777);
		else if((fd = _OPEN(path, m)) < 0)
			fd = _CREATE(path, m, mode & 0777);
	}else
		fd = _OPEN(path, m);
	if(fd < 0)
		return _syserr();
	if((flags & O_DIRECTORY) != 0){
		struct stat st;
		if(fstat(fd, &st) < 0 || !S_ISDIR(st.st_mode)){
			close(fd);
			return _seterr(ENOTDIR);
		}
	}
	_setappend(fd, (flags & O_APPEND) != 0);
	setcloexec(fd, (flags & O_CLOEXEC) != 0);
	return fd;
}

int
creat(const char *path, mode_t mode)
{
	return open(path, O_WRONLY|O_CREAT|O_TRUNC, mode);
}

int
fcntl(int fd, int cmd, ...)
{
	va_list arg;
	int v;

	va_start(arg, cmd);
	v = va_arg(arg, int);
	va_end(arg);
	switch(cmd){
	case F_DUPFD:
		/* the lowest free descriptor at or above v */
		{
			int fds[64], n, nfd;
			n = 0;
			for(;;){
				if((nfd = _DUP(fd, -1)) < 0){
					nfd = _syserr();
					break;
				}
				if(nfd >= v || n == 64)
					break;
				fds[n++] = nfd;
			}
			while(n > 0)
				close(fds[--n]);
			return nfd;
		}
	case F_GETFD:
		return iscloexec(fd) ? FD_CLOEXEC : 0;
	case F_SETFD:
		setcloexec(fd, (v & FD_CLOEXEC) != 0);
		return 0;
	case F_GETFL:
		return _isappend(fd) ? O_APPEND|O_RDWR : O_RDWR;
	case F_SETFL:
		_setappend(fd, (v & O_APPEND) != 0);
		return 0;
	}
	return _seterr(EINVAL);
}

off_t
lseek(int fd, off_t off, int whence)
{
	long long r;

	if((r = _SEEK(fd, off, whence)) < 0)
		return _syserr();
	return r;
}

int
dup(int fd)
{
	int nfd;

	if((nfd = _DUP(fd, -1)) < 0)
		return _syserr();
	_setappend(nfd, _isappend(fd));
	setcloexec(nfd, 0);
	return nfd;
}

int
dup2(int fd, int nfd)
{
	if(fd == nfd)
		return nfd;
	if(_DUP(fd, nfd) < 0)
		return _syserr();
	_setappend(nfd, _isappend(fd));
	setcloexec(nfd, 0);
	return nfd;
}

ssize_t
read(int fd, void *buf, size_t n)
{
	long r;

	if((r = _READ(fd, buf, n)) < 0)
		return _syserr();
	return r;
}

ssize_t
write(int fd, const void *buf, size_t n)
{
	long r;

	if(_isappend(fd))
		_SEEK(fd, 0, SEEK_END);
	if((r = _WRITE(fd, buf, n)) < 0)
		return _syserr();
	return r;
}

ssize_t
pread(int fd, void *buf, size_t n, off_t off)
{
	long r;

	if((r = _PREAD(fd, buf, n, off)) < 0)
		return _syserr();
	return r;
}

ssize_t
pwrite(int fd, const void *buf, size_t n, off_t off)
{
	long r;

	if((r = _PWRITE(fd, buf, n, off)) < 0)
		return _syserr();
	return r;
}

int
close(int fd)
{
	if(_CLOSE(fd) < 0)
		return _syserr();
	_setappend(fd, 0);
	setcloexec(fd, 0);
	return 0;
}

int
pipe(int fd[2])
{
	if(_PIPE(fd) < 0)
		return _syserr();
	_setappend(fd[0], 0);
	_setappend(fd[1], 0);
	setcloexec(fd[0], 0);
	setcloexec(fd[1], 0);
	return 0;
}

int
chdir(const char *path)
{
	if(_CHDIR(path) < 0)
		return _syserr();
	return 0;
}

int
fsync(int fd)
{
	if(_FSYNC(fd) < 0)
		return _syserr();
	return 0;
}

pid_t
fork(void)
{
	int pid;

	if((pid = _FORK()) < 0)
		return _syserr();
	return pid;
}

int
remove(const char *path)
{
	if(_REMOVE(path) < 0)
		return _syserr();
	return 0;
}

int
unlink(const char *path)
{
	struct stat st;

	if(stat(path, &st) == 0 && S_ISDIR(st.st_mode))
		return _seterr(EISDIR);
	return remove(path);
}

/* Torch has no symbolic links (design.md, §5): nothing is one, so readlink fails as POSIX says it does for a file that isn't */
ssize_t
readlink(const char *path, char *buf, size_t n)
{
	struct stat st;

	(void)buf;
	(void)n;
	if(stat(path, &st) < 0)
		return -1;
	return _seterr(EINVAL);
}

int
rmdir(const char *path)
{
	struct stat st;

	if(stat(path, &st) < 0)
		return -1;
	if(!S_ISDIR(st.st_mode))
		return _seterr(ENOTDIR);
	return remove(path);
}

static void
dirtostat(_Dir *d, struct stat *st)
{
	memset(st, 0, sizeof *st);
	st->st_dev = d->dev;
	st->st_rdev = d->type;
	st->st_ino = d->qid.path;
	st->st_mode = d->mode & 0777;
	if(d->mode & _DMDIR)
		st->st_mode |= S_IFDIR;
	else if(d->type == '|')
		st->st_mode |= S_IFIFO;
	else if(d->type == 'c')
		st->st_mode |= S_IFCHR;
	else
		st->st_mode |= S_IFREG;
	st->st_nlink = 1;
	st->st_size = d->length;
	st->st_blksize = 8192;
	st->st_blocks = (d->length + 511) / 512;
	st->st_atim.tv_sec = d->atime;
	st->st_mtim.tv_sec = d->mtime;
	st->st_ctim.tv_sec = d->mtime;
}

int
stat(const char *path, struct stat *st)
{
	_Dir d;

	if(_DIRSTAT(path, &d) < 0)
		return _syserr();
	dirtostat(&d, st);
	return 0;
}

int
fstat(int fd, struct stat *st)
{
	_Dir d;

	if(_DIRFSTAT(fd, &d) < 0)
		return _syserr();
	dirtostat(&d, st);
	return 0;
}

int
mkdir(const char *path, mode_t mode)
{
	int fd;

	if((fd = _CREATE(path, _OREAD|_OEXCL, _DMDIR | (mode & 0777))) < 0)
		return _syserr();
	close(fd);
	return 0;
}

int
chmod(const char *path, mode_t mode)
{
	_Dir d, old;

	if(_DIRSTAT(path, &old) < 0)
		return _syserr();
	_NULLDIR(&d);
	d.mode = (old.mode & ~0777) | (mode & 0777);
	if(_DIRWSTAT(path, &d) < 0)
		return _syserr();
	return 0;
}

int
fchmod(int fd, mode_t mode)
{
	_Dir d, old;

	if(_DIRFSTAT(fd, &old) < 0)
		return _syserr();
	_NULLDIR(&d);
	d.mode = (old.mode & ~0777) | (mode & 0777);
	if(_DIRFWSTAT(fd, &d) < 0)
		return _syserr();
	return 0;
}

mode_t
umask(mode_t m)
{
	(void)m;
	return 0;
}

int
ftruncate(int fd, off_t len)
{
	_Dir d;

	_NULLDIR(&d);
	d.length = len;
	if(_DIRFWSTAT(fd, &d) < 0)
		return _syserr();
	return 0;
}

/* there are no users: everything is the owner's, so read and write are what the mode allows the owner */
int
access(const char *path, int how)
{
	_Dir d;
	unsigned int m;

	if(_DIRSTAT(path, &d) < 0)
		return _syserr();
	m = (d.mode >> 6) & 7;
	if((how & R_OK) && !(m & 4))
		return _seterr(EACCES);
	if((how & W_OK) && !(m & 2))
		return _seterr(EACCES);
	if((how & X_OK) && !(m & 1))
		return _seterr(EACCES);
	return 0;
}

char*
getcwd(char *buf, size_t n)
{
	char path[1024];
	int fd;

	if((fd = _OPEN(".", _OREAD)) < 0){
		_syserr();
		return NULL;
	}
	if(_FD2PATH(fd, path, sizeof path) < 0){
		_syserr();
		close(fd);
		return NULL;
	}
	close(fd);
	if(buf == NULL){
		if(n < strlen(path) + 1)
			n = strlen(path) + 1;
		if((buf = malloc(n)) == NULL){
			_seterr(ENOMEM);
			return NULL;
		}
	}
	if(strlen(path) + 1 > n){
		_seterr(ERANGE);
		return NULL;
	}
	strcpy(buf, path);
	return buf;
}

/* the console, in a window or not */
int
isatty(int fd)
{
	char path[1024];
	size_t n;

	if(_FD2PATH(fd, path, sizeof path) < 0){
		_syserr();
		return 0;
	}
	n = strlen(path);
	if(n >= 4 && strcmp(path + n - 4, "cons") == 0)
		return 1;
	_seterr(ENOTTY);
	return 0;
}

pid_t
getppid(void)
{
	char buf[64], *p;
	int fd;
	ssize_t n;

	if((fd = _OPEN("/dev/ppid", _OREAD)) < 0)
		return 1;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if(n <= 0)
		return 1;
	buf[n] = 0;
	return strtol(buf, &p, 10);
}

uid_t getuid(void) { return 0; }
uid_t geteuid(void) { return 0; }
gid_t getgid(void) { return 0; }
gid_t getegid(void) { return 0; }

long
sysconf(int name)
{
	switch(name){
	case _SC_PAGESIZE:
		return 4096;
	case _SC_CLK_TCK:
		return 100;
	case _SC_OPEN_MAX:
		return 256;
	}
	return _seterr(EINVAL);
}

/* a name with no slash is /bin's, as rc finds programs */
static const char*
binpath(const char *file, char *buf, size_t n)
{
	if(strchr(file, '/') != NULL)
		return file;
	snprintf(buf, n, "/bin/%s", file);
	return buf;
}

/* FD_CLOEXEC's descriptors are closed before the exec is tried, so one that fails has closed them too */
int
execv(const char *path, char *const argv[])
{
	int fd;

	for(fd = 0; fd < Nappend; fd++)
		if(iscloexec(fd))
			close(fd);
	_EXEC(path, argv);
	return _syserr();
}

int
execve(const char *path, char *const argv[], char *const envp[])
{
	(void)envp;
	return execv(path, argv);
}

int
execvp(const char *file, char *const argv[])
{
	char buf[1024];

	return execv(binpath(file, buf, sizeof buf), argv);
}

enum {
	Maxexecl = 256,
};

static int
execlv(const char *path, const char *arg0, va_list arg)
{
	char *argv[Maxexecl+1];
	int n;

	argv[0] = (char*)arg0;
	n = 1;
	while(n < Maxexecl && (argv[n] = va_arg(arg, char*)) != NULL)
		n++;
	if(n == Maxexecl)
		return _seterr(E2BIG);
	return execv(path, argv);
}

int
execl(const char *path, const char *arg0, ...)
{
	va_list arg;
	int r;

	va_start(arg, arg0);
	r = execlv(path, arg0, arg);
	va_end(arg);
	return r;
}

int
execlp(const char *file, const char *arg0, ...)
{
	char buf[1024];
	va_list arg;
	int r;

	va_start(arg, arg0);
	r = execlv(binpath(file, buf, sizeof buf), arg0, arg);
	va_end(arg);
	return r;
}

unsigned
sleep(unsigned secs)
{
	_SLEEP((long)secs * 1000);
	return 0;
}

int
usleep(unsigned usecs)
{
	_SLEEP((usecs + 999) / 1000);
	return 0;
}

unsigned
alarm(unsigned secs)
{
	long left;

	left = _ALARM((long)secs * 1000);
	return left > 0 ? (left + 999) / 1000 : 0;
}

/*
 * A child's exit string as a status: "" is 0, a number that number, the
 * note a process dies of when it isn't caught the signal it means.
 */
int
_statusof(const char *msg)
{
	static struct {
		char	*note;
		int	sig;
	} notes[] = {
		{"interrupt", SIGINT},
		{"hangup", SIGHUP},
		{"alarm", SIGALRM},
		{"kill", SIGKILL},
		{"sys: write on closed pipe", SIGPIPE},
		{"sys: trap: fault", SIGSEGV},
		{"sys: trap: divide", SIGFPE},
		{"sys: trap: illegal", SIGILL},
		{"sys: trap", SIGILL},
	};
	const char *p;
	unsigned i;
	int n;

	if(msg == NULL || *msg == 0)
		return 0;
	n = 0;
	for(p = msg; *p >= '0' && *p <= '9'; p++)
		n = n*10 + *p - '0';
	if(*p == 0 && p - msg <= 3)
		return (n & 0xff) << 8;
	for(i = 0; i < sizeof notes/sizeof notes[0]; i++)
		if(strncmp(msg, notes[i].note, strlen(notes[i].note)) == 0)
			return notes[i].sig;
	return 1 << 8;
}

/* children reaped while waiting for another, for when they're asked for */
typedef struct Dead Dead;
struct Dead {
	pid_t	pid;
	int	status;
	Dead	*next;
};
static Dead	*deads;

pid_t
waitpid(pid_t pid, int *status, int options)
{
	_Waitmsg *w;
	Dead *d, **l;
	pid_t got;
	int st;

	if(options & WNOHANG)
		return _seterr(ENOSYS);
	for(l = &deads; (d = *l) != NULL; l = &d->next)
		if(pid <= 0 || d->pid == pid){
			*l = d->next;
			got = d->pid;
			if(status != NULL)
				*status = d->status;
			free(d);
			return got;
		}
	for(;;){
		if((w = _WAIT()) == NULL)
			return _syserr();
		got = w->pid;
		st = _statusof(w->msg);
		free(w);
		if(pid <= 0 || got == pid){
			if(status != NULL)
				*status = st;
			return got;
		}
		if((d = malloc(sizeof *d)) != NULL){
			d->pid = got;
			d->status = st;
			d->next = deads;
			deads = d;
		}
	}
}

pid_t
wait(int *status)
{
	return waitpid(-1, status, 0);
}

/* directories: read whole, with dirread, and handed out an entry at a time */
struct _DIR {
	int	fd;
	_Dir	*d;
	long	n;
	long	i;
	struct dirent	ent;
};

DIR*
fdopendir(int fd)
{
	DIR *dp;

	if((dp = malloc(sizeof *dp)) == NULL){
		_seterr(ENOMEM);
		return NULL;
	}
	dp->fd = fd;
	dp->d = NULL;
	dp->n = -1;
	dp->i = 0;
	return dp;
}

DIR*
opendir(const char *path)
{
	DIR *dp;
	int fd;

	if((fd = open(path, O_RDONLY|O_DIRECTORY)) < 0)
		return NULL;
	if((dp = fdopendir(fd)) == NULL)
		close(fd);
	return dp;
}

struct dirent*
readdir(DIR *dp)
{
	_Dir *d;

	if(dp->n < 0){
		if((dp->n = _DIRREAD(dp->fd, &dp->d)) < 0){
			dp->n = 0;
			_syserr();
			return NULL;
		}
		dp->i = 0;
	}
	if(dp->i >= dp->n)
		return NULL;
	d = &dp->d[dp->i++];
	dp->ent.d_ino = d->qid.path;
	strncpy(dp->ent.d_name, d->name, sizeof dp->ent.d_name - 1);
	dp->ent.d_name[sizeof dp->ent.d_name - 1] = 0;
	return &dp->ent;
}

void
rewinddir(DIR *dp)
{
	free(dp->d);
	dp->d = NULL;
	dp->n = -1;
	_SEEK(dp->fd, 0, 0);
}

int
closedir(DIR *dp)
{
	int fd;

	fd = dp->fd;
	free(dp->d);
	free(dp);
	return close(fd);
}

int
dirfd(DIR *dp)
{
	return dp->fd;
}

char	*optarg;
int	optind = 1, opterr = 1, optopt;

/* POSIX's getopt: clusters of letters, an argument after a colon's letter, -- ends them */
int
getopt(int argc, char *const argv[], const char *opts)
{
	static int sp = 1;
	const char *p;
	int c;

	if(sp == 1){
		if(optind >= argc || argv[optind][0] != '-' || argv[optind][1] == 0)
			return -1;
		if(strcmp(argv[optind], "--") == 0){
			optind++;
			return -1;
		}
	}
	optopt = c = (unsigned char)argv[optind][sp];
	if(c == ':' || (p = strchr(opts, c)) == NULL){
		if(opterr && opts[0] != ':')
			fprintf(stderr, "%s: unknown option -%c\n", argv[0], c);
		if(argv[optind][++sp] == 0){
			optind++;
			sp = 1;
		}
		return '?';
	}
	if(p[1] == ':'){
		if(argv[optind][sp+1] != 0)
			optarg = &argv[optind++][sp+1];
		else if(++optind >= argc){
			if(opterr && opts[0] != ':')
				fprintf(stderr, "%s: option -%c needs an argument\n", argv[0], c);
			sp = 1;
			return opts[0] == ':' ? ':' : '?';
		}else
			optarg = argv[optind++];
		sp = 1;
	}else{
		if(argv[optind][++sp] == 0){
			sp = 1;
			optind++;
		}
		optarg = NULL;
	}
	return c;
}
