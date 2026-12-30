/*
 * libc.h: Torch's C library (docs/userland.md, "Libraries"), Plan 9's in
 * shape. The system calls are docs/abi.md's; there is no errno: a call
 * that fails returns -1 and errstr (or %r in print) says why.
 *
 * print's verbs are C's (d i u x X o c s p, sizes hh h l ll z, flags - 0 #,
 * width and precision), plus %r, the error string, which takes no argument.
 */

enum {
	/* open and create (docs/abi.md, "Constants") */
	OREAD	= 0,
	OWRITE	= 1,
	ORDWR	= 2,
	OEXEC	= 3,
	OTRUNC	= 0x10,
	OCEXEC	= 0x20,
	ORCLOSE	= 0x40,
	OEXCL	= 0x1000,

	/* rfork */
	RFNAMEG	= 1<<0,
	RFENVG	= 1<<1,
	RFFDG	= 1<<2,
	RFNOTEG	= 1<<3,
	RFPROC	= 1<<4,
	RFMEM	= 1<<5,
	RFNOWAIT = 1<<6,
	RFCNAMEG = 1<<10,
	RFCENVG	= 1<<11,
	RFCFDG	= 1<<12,
	RFREND	= 1<<13,
	RFNOMNT	= 1<<14,

	/* bind and mount */
	MREPL	= 0,
	MBEFORE	= 1,
	MAFTER	= 2,
	MORDER	= 3,
	MCREATE	= 4,
	MCACHE	= 16,

	/* noted */
	NCONT	= 0,
	NDFLT	= 1,

	ERRMAX	= 256,		/* an error string, with its 0 */
	STATFIXLEN = 49,	/* a stat record with every string empty */
	BIT16SZ	= 2,
};

#define DMDIR		0x80000000U
#define DMAPPEND	0x40000000U
#define DMEXCL		0x20000000U

/* the top of the stack, kept up to date by the kernel (docs/abi.md) */
typedef struct Tos Tos;
struct Tos {
	u64	pid;
	u64	ucycles;
	u64	kcycles;
	u64	cyclefreq;
};
extern Tos *_tos;

/* the system calls */
int	open(char*, int);
int	create(char*, int, u32);
int	close(int);
long	pread(int, void*, long, vlong);
long	pwrite(int, void*, long, vlong);
vlong	seek(int, vlong, int);
int	remove(char*);
int	stat(char*, uchar*, int);
int	fstat(int, uchar*, int);
int	wstat(char*, uchar*, int);
int	fwstat(int, uchar*, int);
int	dup(int, int);
int	pipe(int*);
int	chdir(char*);
int	fd2path(int, char*, int);
int	bind(char*, char*, int);
int	mount(int, int, char*, int, char*);
int	unmount(char*, char*);
int	fversion(int, int, char*, int);
int	rfork(int);
int	exec(char*, char**);
noreturn void	exits(char*);
int	await(char*, int);
int	errstr(char*, uint);
int	sleep(long);
vlong	nsec(void);
int	brk(void*);		/* the end of BSS: page-aligned up; malloc's arena moves with it */
void*	sbrk(usize);		/* n bytes more (to a page): the old end, or (void*)-1 */
int	notify(void (*)(void*, char*));
int	noted(int);
long	alarm(long);
void*	segattach(int, char*, void*, usize);	/* "shared": memory its children share, RFMEM or not; nil if it fails */
int	segdetach(void*);
int	segfree(void*, usize);	/* the whole pages in it read as zeros again */
void*	rendezvous(void*, void*);	/* (void*)-1 if interrupted */
int	semacquire(long*, int);	/* 1 if taken; 0 if not and not to wait; -1 interrupted */
int	tsemacquire(long*, long);	/* 1 if taken, 0 if the milliseconds passed first */
long	semrelease(long*, long);

/* sys.c */
long	read(int, void*, long);
long	write(int, void*, long);
int	getpid(void);
void**	privalloc(void);	/* a word each process has its own of, though they share memory */
void	werrstr(const char*, ...);
noreturn void	sysfatal(const char*, ...);
extern char *argv0;

/* fmt.c */
int	print(const char*, ...) __attribute__((format(printf, 1, 2)));
int	fprint(int, const char*, ...) __attribute__((format(printf, 2, 3)));
int	snprint(char*, int, const char*, ...) __attribute__((format(printf, 3, 4)));
int	vfprint(int, const char*, va_list);
int	vsnprint(char*, int, const char*, va_list);

/* string.c */
void*	memset(void*, int, usize);
void*	memmove(void*, const void*, usize);
void*	memcpy(void*, const void*, usize);
int	memcmp(const void*, const void*, usize);
void*	memchr(const void*, int, usize);
usize	strlen(const char*);
int	strcmp(const char*, const char*);
int	strncmp(const char*, const char*, usize);
char*	strchr(const char*, int);
char*	strrchr(const char*, int);
char*	strstr(const char*, const char*);
char*	strcpy(char*, const char*);
char*	strecpy(char*, char*, const char*);	/* copy, never past the end given; returns where the 0 went */
long	strtol(const char*, char**, int);
int	atoi(const char*);

/* dir.c: a file's qid and stat record (docs/abi.md), and reading a directory */
enum {
	QTDIR	= 0x80,
	QTAPPEND = 0x40,
	QTEXCL	= 0x20,
	QTMOUNT	= 0x10,
	QTAUTH	= 0x08,
	QTFILE	= 0x00,
};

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
	u32	atime;
	u32	mtime;
	vlong	length;
	char	*name;
	char	*uid;
	char	*gid;
	char	*muid;
};

int	dirstat(char*, Dir*);
int	dirfstat(int, Dir*);
long	dirread(int, Dir**);
int	dirwstat(char*, Dir*);
int	dirfwstat(int, Dir*);
int	convM2D(uchar*, int, Dir*, char*);
uint	convD2M(Dir*, uchar*, uint);	/* the record's size; BIT16SZ if only its size fit, 0 if not even that */
uint	sizeD2M(Dir*);
int	statcheck(uchar*, uint);	/* 0 if a well-made stat record of exactly that many bytes */
void	nulldir(Dir*);	/* every field "leave as it is", for dirwstat */
int	fsync(int);	/* the file's changes on the disk: a dirfwstat of a nulldir */

/* malloc.c */
void*	malloc(usize);
void*	mallocz(usize, int);	/* zeroed if the int is nonzero */
void*	realloc(void*, usize);
void	free(void*);
usize	msize(void*);		/* what the block can hold, at least what was asked */
int	mallocholes(uintptr*, usize*, int);	/* the free blocks, for heap(1): how many */

/* fmt.c: a string made to measure, which the caller frees; nil if memory ran out */
char*	smprint(const char*, ...) __attribute__((format(printf, 1, 2)));
char*	vsmprint(const char*, va_list);

/* string.c */
char*	strdup(const char*);
char*	strcat(char*, const char*);
int	getfields(char*, char**, int, int, const char*);
int	tokenize(char*, char**, int);	/* rc's quoting: '' a quote, spaces split */

/*
 * setjmp.S: the registers a call keeps, the stack pointer, the return
 * address: 8 words on x86-64, 21 on AArch64 (x19-x30, sp, d8-d15).
 */
typedef uintptr jmp_buf[21];
int	setjmp(jmp_buf) __attribute__((returns_twice));
noreturn void	longjmp(jmp_buf, int);

/* qsort.c */
void	qsort(void*, usize, usize, int (*)(const void*, const void*));

/* utf.c: UTF-8 (Plan 9's names) */
enum {
	UTFmax	= 4,		/* bytes in a rune at most */
	Runeself = 0x80,	/* below this, a byte is a rune */
	Runeerror = 0xFFFD,	/* what a bad sequence decodes to */
	Runemax	= 0x10FFFF,
};
int	chartorune(Rune*, const char*);
int	runetochar(char*, const Rune*);
int	runelen(Rune);
int	fullrune(const char*, int);
int	utflen(const char*);
char*	utfrune(const char*, Rune);

/* lock.c: a lock for processes sharing memory; waiting is semacquire's */
typedef struct Lock Lock;
struct Lock {
	long	key;
	long	sem;
};
void	lock(Lock*);
void	unlock(Lock*);
int	canlock(Lock*);
long	ainc(long*);		/* the value after */
long	adec(long*);
int	cas(long*, long, long);	/* if *p is old, make it new: 1 if it was */

/* proc.c: processes, as Plan 9's library has them on rfork and await */
typedef struct Waitmsg Waitmsg;
struct Waitmsg {
	int	pid;
	long	time[3];	/* user, system and real time, milliseconds */
	char	*msg;		/* "" for success */
};
int	fork(void);
Waitmsg*	wait(void);	/* the next child's end, one allocation to free; nil if none */
int	waitpid(void);
int	postnote(int, int, char*);
enum {
	PNPROC	= 1,	/* postnote to one process */
	PNGROUP	= 2,	/* to its note group */
};
noreturn void	abort(void);

/* ns.c: a namespace from a file of bind and unmount commands (newns: a clean one first) */
int	newns(char *user, char *file);
int	addns(char *user, char *file);
int	nstext(char *name, char *text);	/* the commands in text, which it cuts up; name is for what fails */

/* dial.c: network calls (docs/network.md, "Connections") */
enum {
	Netdirlen = 64,		/* a conversation's directory, /net/tcp/5 */
};
int	dial(char *addr, char *local, char *dir, int *cfdp);	/* the data's fd; nil for what isn't wanted */
int	announce(char *addr, char *dir);	/* the ctl's fd: the port is ours until it's closed */
int	listen(char *dir, char *newdir);	/* wait for a call: its ctl's fd */
int	accept(int cfd, char *dir);		/* and its data's */
int	hangup(int cfd);
char*	netmkaddr(char*, char *defnet, char *defsrv);	/* static */

/* env.c: the environment is /env, a file per variable */
char*	getenv(const char*);	/* the value, malloc'd; nil if not set */
int	putenv(const char*, const char*);

/* time.c: the date, for people (UTC until there are time zones) */
typedef struct Tm Tm;
struct Tm {
	int	sec;
	int	min;
	int	hour;
	int	mday;	/* 1-31 */
	int	mon;	/* 0-11 */
	int	year;	/* the year itself, 2026 */
	int	wday;	/* 0 is Sunday */
	int	yday;	/* 0-365 */
};
Tm*	gmtime(vlong);	/* a static Tm */
char*	asctime(Tm*);	/* "Sat Nov 21 12:00:00 UTC 2026\n", static */
long	time(long*);	/* seconds since 1970 */

/*
 * Options, Plan 9's way: ARGBEGIN{ case 'x': ... default: usage(); }ARGEND
 * leaves argc and argv at the first argument that isn't an option. ARGF()
 * is an option's argument (nil if there isn't one), EARGF(x) the same,
 * doing x when there isn't; ARGC() the option letter. _argt starts as
 * nil: ARGEND's USED reads it, and QBE refuses to read what nothing
 * stored (cproc, D18).
 */
#define ARGBEGIN	for(argv++, argc--; argv[0] != nil && argv[0][0] == '-' && argv[0][1] != 0; argc--, argv++){ \
				char *_args, *_argt = nil; \
				int _argc; \
				_args = &argv[0][1]; \
				if(_args[0] == '-' && _args[1] == 0){ \
					argc--; \
					argv++; \
					break; \
				} \
				_argc = 0; \
				while(*_args != 0 && (_argc = *_args++) != 0) \
					switch(_argc)
#define ARGEND		USED(_argt); USED(_argc); USED(_args); } USED(argv); USED(argc);
#define ARGF()		(_argt = _args, _args = "", (*_argt != 0 ? _argt : argv[1] != nil ? (argc--, *++argv) : nil))
#define EARGF(x)	(_argt = _args, _args = "", (*_argt != 0 ? _argt : argv[1] != nil ? (argc--, *++argv) : ((x), abort(), (char*)nil)))
#define ARGC()		_argc
