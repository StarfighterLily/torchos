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

	/* noted */
	NCONT	= 0,
	NDFLT	= 1,

	ERRMAX	= 256,		/* an error string, with its 0 */
	STATFIXLEN = 49,	/* a stat record with every string empty */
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
int	dup(int, int);
int	pipe(int*);
int	chdir(char*);
int	fd2path(int, char*, int);
int	rfork(int);
int	exec(char*, char**);
noreturn void	exits(char*);
int	await(char*, int);
int	errstr(char*, uint);
int	sleep(long);
vlong	nsec(void);
int	brk(void*);
int	notify(void (*)(void*, char*));
int	noted(int);
long	alarm(long);

/* sys.c */
long	read(int, void*, long);
long	write(int, void*, long);
int	getpid(void);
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
int	convM2D(uchar*, int, Dir*, char*);
void	nulldir(Dir*);

/* malloc.c */
void*	malloc(usize);
void	free(void*);
