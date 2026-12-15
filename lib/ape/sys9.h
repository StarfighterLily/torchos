/*
 * sys9.h: libc's calls (lib/libc/include/libc.h) under names of their
 * own, for ape's code. ape's headers give the plain names to POSIX's
 * meanings, so this is how ape reaches Torch's own open, stat, dup and the
 * rest: each is declared again here with an asm label naming libc's
 * symbol, as Plan 9's APE had _OPEN and its kin. The types are libc's,
 * spelled in C's words.
 */

enum {
	/* open and create (docs/abi.md, "Constants") */
	_OREAD	= 0,
	_OWRITE	= 1,
	_ORDWR	= 2,
	_OEXEC	= 3,
	_OTRUNC	= 0x10,
	_OCEXEC	= 0x20,
	_ORCLOSE = 0x40,
	_OEXCL	= 0x1000,

	_RFFDG	= 1<<2,
	_RFPROC	= 1<<4,

	_NCONT	= 0,
	_NDFLT	= 1,

	_PNPROC	= 1,
	_PNGROUP = 2,

	_ERRMAX	= 256,
	_QTDIR	= 0x80,
};
#define _DMDIR		0x80000000U
#define _DMAPPEND	0x40000000U

/* libc's Dir, field for field */
typedef struct _Qid _Qid;
struct _Qid {
	unsigned long long	path;
	unsigned int	vers;
	unsigned char	type;
};
typedef struct _Dir _Dir;
struct _Dir {
	unsigned short	type;
	unsigned int	dev;
	_Qid	qid;
	unsigned int	mode;
	unsigned int	atime;
	unsigned int	mtime;
	long long	length;
	char	*name;
	char	*uid;
	char	*gid;
	char	*muid;
};

/* libc's Tos, which the kernel keeps at the top of the stack */
typedef struct _Tos _Tos;
struct _Tos {
	unsigned long long	pid;
	unsigned long long	ucycles;
	unsigned long long	kcycles;
	unsigned long long	cyclefreq;
};
extern _Tos	*_tos;

typedef struct _Waitmsg _Waitmsg;
struct _Waitmsg {
	int	pid;
	long	time[3];
	char	*msg;
};

int	_OPEN(const char*, int) __asm__("open");
long	_READ(int, void*, long) __asm__("read");
long	_WRITE(int, const void*, long) __asm__("write");
long	_PREAD(int, void*, long, long long) __asm__("pread");
long	_PWRITE(int, const void*, long, long long) __asm__("pwrite");
int	_CLOSE(int) __asm__("close");
int	_PIPE(int*) __asm__("pipe");
int	_CHDIR(const char*) __asm__("chdir");
int	_FORK(void) __asm__("fork");
int	_FSYNC(int) __asm__("fsync");
int	_REMOVE(const char*) __asm__("remove");
int	_CREATE(const char*, int, unsigned int) __asm__("create");
long long	_SEEK(int, long long, int) __asm__("seek");
int	_DUP(int, int) __asm__("dup");
int	_EXEC(const char*, char *const*) __asm__("exec");
_Noreturn void	_EXITS(const char*) __asm__("exits");
int	_ERRSTR(char*, unsigned int) __asm__("errstr");
void	_WERRSTR(const char*, ...) __asm__("werrstr");
int	_FD2PATH(int, char*, int) __asm__("fd2path");
int	_SLEEP(long) __asm__("sleep");
long	_ALARM(long) __asm__("alarm");
long long	_NSEC(void) __asm__("nsec");
int	_NOTIFY(void (*)(void*, char*)) __asm__("notify");
int	_NOTED(int) __asm__("noted");
int	_POSTNOTE(int, int, char*) __asm__("postnote");
_Waitmsg*	_WAIT(void) __asm__("wait");
int	_DIRSTAT(const char*, _Dir*) __asm__("dirstat");
int	_DIRFSTAT(int, _Dir*) __asm__("dirfstat");
long	_DIRREAD(int, _Dir**) __asm__("dirread");
int	_DIRWSTAT(const char*, _Dir*) __asm__("dirwstat");
int	_DIRFWSTAT(int, _Dir*) __asm__("dirfwstat");
void	_NULLDIR(_Dir*) __asm__("nulldir");
char*	_GETENV(const char*) __asm__("getenv");
int	_PUTENV(const char*, const char*) __asm__("putenv");

/* ape's own, between its files */
int	_syserr(void);		/* errno from the error string; -1 */
int	_seterr(int);		/* errno set to that; -1 */
void	_stdioexit(void);	/* every stream flushed */
int	_isappend(int);		/* opened with O_APPEND */
void	_setappend(int, int);
int	_statusof(const char*);	/* a wait status from an exit string */
