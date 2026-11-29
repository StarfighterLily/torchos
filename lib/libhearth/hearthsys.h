/*
 * hearthsys.h, Torch's programs': what Hearth's shared code
 * (kernel/port/hearth/) is given in user mode, for mkhearth(8) and
 * hearthck(8), under the kernel's names (docs/storage.md, "In the
 * kernel: #H"). Errors are setjmp and longjmp, as the host's
 * (tools/hearth/hearthsys.h); the block cache is sys.c's, over a file
 * descriptor, single-threaded.
 */
#include <u.h>
#include <libc.h>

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
	Nerrlab	= 32,		/* as the kernel's */
	Bsize	= 4096,
	Bdirty	= 2,
	Bpinned	= 4,	/* changed, not to be written until bdwrite or bwrite */
};

/* errors, as the kernel's: waserror is 0, then 1 when error() comes back to it */
jmp_buf*	errlab(void);
extern int	hnerrlab;
#define waserror()	setjmp(*errlab())
#define poperror()	(hnerrlab--)
noreturn void	error(char*);
noreturn void	nexterror(void);
noreturn void	errorf(char *fmt, ...) __attribute__((format(printf, 1, 2)));
char*		herrstr(void);

/*
 * The block cache: a Bdev is a file as blocks. Blocks not held, dirty or
 * pinned are forgotten when there are more than Bcachemax; dirty ones are
 * written then too (as the kernel's are past bdirtymax), so a Hearth of
 * any size is checked or filled in a bounded amount of memory. bsync
 * writes the dirty ones in order, contiguous runs as one pwrite, and
 * fsyncs the file: out of the disk's own cache too.
 */
typedef struct Bdev Bdev;
typedef struct Buf Buf;
struct Bdev {
	int	fd;
	uvlong	base;		/* the byte of it block 0 is at */
	uvlong	nblock;
	u64	nread, nwrite;
	int	unflushed;	/* written since the last fsync */
	usize	ncached;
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
Bdev*	bdevopen(int fd, uvlong base, uvlong nblock);
void	bdevclose(Bdev*);	/* writes what's dirty: error if it can't; the fd stays open */
Buf*	bread(Bdev*, uvlong no);
Buf*	bget(Bdev*, uvlong no);
void	bahead(Bdev*, uvlong no, int n);	/* n blocks that will be wanted, read in one transfer */
void	brelse(Buf*);
void	bdwrite(Buf*);
void	bwrite(Buf*);
void	bpin(Buf*);
void	bdiscard(Buf*);
void	bsync(Bdev*);
