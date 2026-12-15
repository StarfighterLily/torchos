/*
 * errno.c: errno from Torch's error strings (errno.h says why). When a
 * call fails, _syserr reads the error string, keeps it, and sets errno
 * from the words in it; strerror of that same number gives the string
 * itself, so "cannot open x: file does not exist" says what the kernel
 * or the file server said, not a gloss of it.
 */
#include <errno.h>
#include <string.h>
#include <stdio.h>
#include "sys9.h"

int	errno;

static char	lasterr[_ERRMAX];
static int	lastno;

static struct {
	char	*words;
	int	no;
} errmap[] = {
	{"process does not exist", ESRCH},	/* before "does not exist" */
	{"does not exist", ENOENT},
	{"not found", ENOENT},
	{"no such file", ENOENT},
	{"permission denied", EACCES},
	{"already exists", EEXIST},
	{"is a directory", EISDIR},
	{"not a directory", ENOTDIR},
	{"interrupted", EINTR},
	{"out of memory", ENOMEM},
	{"name too long", ENAMETOOLONG},
	{"fd out of range", EBADF},
	{"inappropriate use of fd", EBADF},
	{"bad executable", ENOEXEC},
	{"no living children", ECHILD},
	{"read-only", EROFS},
	{"file in use", EBUSY},
	{"hungup", EPIPE},
	{"closed pipe", EPIPE},
	{"file too big", EFBIG},
	{"too big", E2BIG},
	{"bad arg", EINVAL},
	{"bad address", EFAULT},
	{"not empty", ENOTEMPTY},
	{"no space", ENOSPC},
	{"disk full", ENOSPC},
	{"refused", ECONNREFUSED},
	{"timed out", ETIMEDOUT},
	{"not in this kernel", ENOSYS},
	{"bad system call", ENOSYS},
};

/* the error string, made errno; for a failing call to return */
int
_syserr(void)
{
	char buf[_ERRMAX], back[_ERRMAX];
	unsigned i;

	buf[0] = 0;
	_ERRSTR(buf, sizeof buf);
	strcpy(back, buf);
	_ERRSTR(back, sizeof back);	/* swapped back, so the next errstr still sees it */
	errno = EIO;
	for(i = 0; i < sizeof errmap/sizeof errmap[0]; i++)
		if(strstr(buf, errmap[i].words) != NULL){
			errno = errmap[i].no;
			break;
		}
	strncpy(lasterr, buf, sizeof lasterr - 1);
	lastno = errno;
	return -1;
}

/* errno set by ape itself, with the usual words; -1 */
int
_seterr(int no)
{
	errno = no;
	lastno = 0;
	return -1;
}

static struct {
	int	no;
	char	*s;
} errstrs[] = {
	{EPERM, "operation not permitted"},
	{ENOENT, "file does not exist"},
	{ESRCH, "process does not exist"},
	{EINTR, "interrupted"},
	{EIO, "i/o error"},
	{ENXIO, "no such device or address"},
	{E2BIG, "argument list too long"},
	{ENOEXEC, "bad executable"},
	{EBADF, "bad file descriptor"},
	{ECHILD, "no living children"},
	{EAGAIN, "resource temporarily unavailable"},
	{ENOMEM, "out of memory"},
	{EACCES, "permission denied"},
	{EFAULT, "bad address"},
	{EBUSY, "file in use"},
	{EEXIST, "file already exists"},
	{EXDEV, "rename across directories"},
	{ENODEV, "no such device"},
	{ENOTDIR, "not a directory"},
	{EISDIR, "file is a directory"},
	{EINVAL, "invalid argument"},
	{ENFILE, "too many open files"},
	{EMFILE, "too many open files"},
	{ENOTTY, "not a terminal"},
	{EFBIG, "file too big"},
	{ENOSPC, "no space left on device"},
	{ESPIPE, "illegal seek"},
	{EROFS, "file system read-only"},
	{EMLINK, "too many links"},
	{EPIPE, "broken pipe"},
	{EDOM, "argument out of domain"},
	{ERANGE, "result out of range"},
	{ENAMETOOLONG, "name too long"},
	{ENOSYS, "not implemented"},
	{ENOTEMPTY, "directory not empty"},
	{EILSEQ, "illegal byte sequence"},
	{ENOTSUP, "not supported"},
	{ETIMEDOUT, "timed out"},
	{ECONNREFUSED, "connection refused"},
};

char*
strerror(int no)
{
	static char unknown[32];
	unsigned i;

	if(no != 0 && no == lastno && lasterr[0] != 0)
		return lasterr;
	if(no == 0)
		return "no error";
	for(i = 0; i < sizeof errstrs/sizeof errstrs[0]; i++)
		if(errstrs[i].no == no)
			return errstrs[i].s;
	snprintf(unknown, sizeof unknown, "error %d", no);
	return unknown;
}

void
perror(const char *s)
{
	if(s != NULL && *s != 0)
		fprintf(stderr, "%s: %s\n", s, strerror(errno));
	else
		fprintf(stderr, "%s\n", strerror(errno));
}
