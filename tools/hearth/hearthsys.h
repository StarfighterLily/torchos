/*
 * hearthsys.h, the host's: what Hearth's shared code (kernel/port/hearth/)
 * is given in the host tools, under the kernel's names (docs/storage.md,
 * "In the kernel: #H"). Errors are setjmp and longjmp; the block cache
 * is host.c's, over a file or memory, single-threaded.
 */
#define _FILE_OFFSET_BITS 64
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <setjmp.h>

typedef unsigned char		uchar;
typedef unsigned short		ushort;
typedef unsigned int		uint;
typedef long long		vlong;
typedef unsigned long long	uvlong;
typedef unsigned char		u8;
typedef unsigned short		u16;
typedef unsigned int		u32;
typedef unsigned long long	u64;
typedef size_t			usize;

#define nil		((void*)0)
#define nelem(x)	(sizeof(x)/sizeof((x)[0]))
#define USED(x)		((void)(x))
#define noreturn	_Noreturn

#define DMDIR		0x80000000U
#define DMAPPEND	0x40000000U
#define DMEXCL		0x20000000U

/* the kernel's error strings that Hearth uses (kernel/include/error.h) */
#define Enomem		"out of memory"
#define Enonexist	"file does not exist"
#define Einuse		"file in use"
#define Eisdir		"file is a directory"
#define Enotdir		"not a directory"
#define Etoolong	"name too long"
#define Erdonly		"file system read-only"
#define Eexist		"file already exists"
#define Efbig		"file too big"
#define Ebadarg		"bad arg in system call"
#define Eio		"i/o error"
#define Eblock		"block number out of range"

enum {
	ERRMAX	= 128,
	Nerrlab	= 32,		/* as the kernel's, so the tests find nesting too deep for it */
	Bsize	= 4096,
	Bdirty	= 2,
	Bpinned	= 4,	/* changed, not to be written until bdwrite or bwrite */
};

/* errors, as the kernel's: waserror is 0, then 1 when error() comes back to it */
extern jmp_buf	herrlab[Nerrlab];
extern int	hnerrlab;
jmp_buf*	errlab(void);
#define waserror()	setjmp(*errlab())
#define poperror()	(hnerrlab--)
noreturn void	error(char*);
noreturn void	nexterror(void);
noreturn void	errorf(char *fmt, ...) __attribute__((format(printf, 1, 2)));
char*		herrstr(void);

int	print(const char*, ...) __attribute__((format(printf, 1, 2)));
int	snprint(char*, usize, const char*, ...) __attribute__((format(printf, 3, 4)));
vlong	nsec(void);
extern vlong	hosttime;	/* what nsec says, if not 0 */
extern int	hostquiet;	/* tests: print says nothing */

/*
 * The block cache: a Bdev is a file (or memory) as blocks; every block
 * touched stays cached, and bsync writes the dirty ones, not the pinned.
 * A Buf held twice (which would deadlock the kernel) is a fatal error, and
 * so is an unreleased one at bdevclose: tests check bheld after each
 * operation. For the crash tests: shuffle puts each bsync's writes in a
 * random order, as a disk may; logwrite sees every write that's done; and
 * writes past wlimit (if not 0) are dropped as if the machine had stopped.
 */
typedef struct Bdev Bdev;
typedef struct Buf Buf;
struct Bdev {
	FILE	*f;
	uvlong	base;		/* from this byte of it */
	uchar	*mem;		/* or this, nblock*Bsize bytes */
	uvlong	nblock;
	u64	nread, nwrite;
	int	held;		/* Bufs held now */
	int	(*fault)(Bdev*, uvlong no, int write);	/* tests: nonzero fails the transfer */
	u64	(*shuffle)(u64 n);	/* tests: a random number below n */
	void	(*logwrite)(Bdev*, uvlong no, uchar *data);
	u64	wlimit;
	Buf	**hash;
	int	nhash;
	Buf	*all;
};
struct Buf {
	Bdev	*dev;
	uvlong	no;
	uchar	*data;
	int	checked;	/* the holder's: what Hearth checked data as since it was read, or 0 */
	int	flags;		/* Bdirty, Bpinned */
	int	held;
	int	valid;
	Buf	*hnext;
	Buf	*next;
};
Bdev*	bdevfile(char *path, uvlong base, uvlong nblock, int create);	/* nblock 0: to the file's end */
Bdev*	bdevmem(uchar *mem, uvlong nblock);
void	bdevclose(Bdev*);
Buf*	bread(Bdev*, uvlong no);
Buf*	bget(Bdev*, uvlong no);
void	bahead(Bdev*, uvlong no, int n);
void	brelse(Buf*);
void	bdwrite(Buf*);
void	bwrite(Buf*);
void	bpin(Buf*);
void	bdiscard(Buf*);
void	bsync(Bdev*);
void	bforget(Bdev*);		/* drop every clean block: the next read is from the disk */
void	bcrash(Bdev*);		/* drop every block, dirty or not, as a crash would */
