/*
 * unistd.h. Every call that can fail is ape's, under a symbol of its own
 * (design.md, D17), since libc's say why only in the error string and
 * POSIX's set errno; dup and sleep mean something else in libc anyway (dup
 * takes two descriptors, sleep milliseconds). exec's environment is /env,
 * which a child shares or copies: execve's is ignored.
 */
#ifndef _APE_UNISTD_H
#define _APE_UNISTD_H

#include <sys/types.h>

#define STDIN_FILENO	0
#define STDOUT_FILENO	1
#define STDERR_FILENO	2

#ifndef SEEK_SET
#define SEEK_SET	0
#define SEEK_CUR	1
#define SEEK_END	2
#endif

#define F_OK	0
#define X_OK	1
#define W_OK	2
#define R_OK	4

extern char	**environ;
extern char	*optarg;
extern int	optind, opterr, optopt;

ssize_t	read(int, void*, size_t) __asm__("_ape_read");
ssize_t	write(int, const void*, size_t) __asm__("_ape_write");
ssize_t	pread(int, void*, size_t, off_t) __asm__("_ape_pread");
ssize_t	pwrite(int, const void*, size_t, off_t) __asm__("_ape_pwrite");
int	close(int) __asm__("_ape_close");
off_t	lseek(int, off_t, int);
int	dup(int) __asm__("_ape_dup");
int	dup2(int, int);
int	pipe(int[2]) __asm__("_ape_pipe");
int	unlink(const char*);
int	rmdir(const char*);
ssize_t	readlink(const char*, char*, size_t);
int	access(const char*, int);
int	chdir(const char*) __asm__("_ape_chdir");
char*	getcwd(char*, size_t);
int	isatty(int);
int	ftruncate(int, off_t);
int	fsync(int) __asm__("_ape_fsync");

pid_t	fork(void) __asm__("_ape_fork");
pid_t	getpid(void);
pid_t	getppid(void);
int	execv(const char*, char *const[]);
int	execvp(const char*, char *const[]);
int	execve(const char*, char *const[], char *const[]);
int	execl(const char*, const char*, ...);
int	execlp(const char*, const char*, ...);
_Noreturn void	_exit(int);

unsigned	sleep(unsigned) __asm__("_ape_sleep");
int	usleep(unsigned);
unsigned	alarm(unsigned) __asm__("_ape_alarm");

int	getopt(int, char *const[], const char*);
long	sysconf(int);
#define _SC_PAGESIZE	1
#define _SC_CLK_TCK	2
#define _SC_OPEN_MAX	3

uid_t	getuid(void);
uid_t	geteuid(void);
gid_t	getgid(void);
gid_t	getegid(void);

#endif
