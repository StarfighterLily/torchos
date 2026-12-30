/*
 * prog.h: what a program of Torch's (cmd/) uses of Torch's C library,
 * on the host's (prog.c), so that it can be run there with the
 * sanitizers (docs/build.md, "Host unit tests"). Included before
 * everything else (clang -include); the program's main is progmain, and
 * Torch's names that are also the host's have a t_ before them. A long
 * is 32 bits on some hosts, so what's tested stays small.
 */
#pragma once

#include <u.h>
#include <libc.h>

#define main		progmain
#define open		t_open
#define create		t_create
#define read		t_read
#define write		t_write
#define close		t_close
#define seek		t_seek
#define pread		t_pread
#define pwrite		t_pwrite
#define fsync		t_fsync
#define exits		t_exits
#define print		t_print
#define fprint		t_fprint
#define snprint		t_snprint
#define smprint		t_smprint
#define vsnprint	t_vsnprint
#define vsmprint	t_vsmprint
#define fork		t_fork
#define exec		t_exec
#define waitpid		t_waitpid
#define strdup		t_strdup
#define wait		t_wait
#define getpid		t_getpid
#define remove		t_remove
#define sleep		t_sleep
#define time		t_time
#define gmtime		t_gmtime

enum {
	OREAD	= 0,
	OWRITE	= 1,
	ORDWR	= 2,
	NCONT	= 0,
	NDFLT	= 1,
};

#define DMDIR		0x80000000U

typedef struct Qid Qid;
struct Qid {
	u64	path;
	u32	vers;
	u8	type;
};

typedef struct Dir Dir;
struct Dir {
	u16	type;
	u32	dev;
	Qid	qid;
	u32	mode;
	u32	mtime;
	vlong	length;
	char	*name;
};

#ifdef PROG_HOSTJMP
/*
 * the host C library's, for a program that jumps out of deep frames (ec):
 * with ASan, a builtin longjmp crashes on Windows, and the library's
 * unwinds the frames as ASan expects
 */
#include <setjmp.h>
#else
typedef long long jmp_buf[64];
#define setjmp(b)	__builtin_setjmp((void**)(b))
#define longjmp(b, v)	__builtin_longjmp((void**)(b), 1)
#endif

int	open(char*, int);
int	create(char*, int, u32);
int	close(int);
long	read(int, void*, long);
long	write(int, void*, long);
vlong	seek(int, vlong, int);
int	tokenize(char*, char**, int);		/* at blanks: none of the quoting */
long	pread(int, void*, long, vlong);		/* these two move the file's offset, as Torch's don't */
long	pwrite(int, void*, long, vlong);	/* PROG_WRITES=n: the n'th is cut short, and the program ends */
int	fsync(int);		/* nothing to do */
noreturn void	exits(char*);
noreturn void	sysfatal(const char*, ...);
int	print(const char*, ...) __attribute__((format(printf, 1, 2)));
int	fprint(int, const char*, ...) __attribute__((format(printf, 2, 3)));
int	snprint(char*, int, const char*, ...) __attribute__((format(printf, 3, 4)));
char*	smprint(const char*, ...) __attribute__((format(printf, 1, 2)));
int	vsnprint(char*, int, const char*, va_list);
char*	vsmprint(const char*, va_list);
char*	strdup(const char*);
int	dirstat(char*, Dir*);
int	dirfstat(int, Dir*);
long	dirread(int, Dir**);
int	notify(void (*)(void*, char*));
int	noted(int);
int	fork(void);
int	exec(char*, char**);
int	waitpid(void);

typedef struct Waitmsg Waitmsg;
struct Waitmsg {
	int	pid;
	long	time[3];
	char	*msg;
};
Waitmsg*	wait(void);
int	getpid(void);
int	remove(char*);
int	sleep(long);

typedef struct Tm Tm;
struct Tm {
	int	sec;
	int	min;
	int	hour;
	int	mday;
	int	mon;
	int	year;
	int	wday;
	int	yday;
};
Tm*	gmtime(vlong);
long	time(long*);

#define ARGBEGIN	for(argv++, argc--; argv[0] != nil && argv[0][0] == '-' && argv[0][1] != 0; argc--, argv++){ \
				char *_args, *_argt; \
				int _argc; \
				_args = &argv[0][1]; \
				if(_args[0] == '-' && _args[1] == 0){ \
					argc--; \
					argv++; \
					break; \
				} \
				_argc = 0; \
				_argt = nil; \
				while(*_args != 0 && (_argc = *_args++) != 0) \
					switch(_argc)
#define ARGEND		USED(_argt); USED(_argc); USED(_args); } USED(argv); USED(argc);
#define EARGF(x)	(_argt = _args, _args = "", (*_argt != 0 ? _argt : argv[1] != nil ? (argc--, *++argv) : ((x), abort(), (char*)nil)))
#define ARGC()		_argc
