/*
 * fcntl.h. open's low bits are Torch's own modes (docs/abi.md,
 * "Constants": O_TRUNC is OTRUNC, O_CLOEXEC OCEXEC, O_EXCL OEXCL), so
 * they pass through; O_CREAT and O_APPEND are ape's, above them. open is
 * POSIX's, under a symbol of its own (design.md, D17).
 */
#ifndef _APE_FCNTL_H
#define _APE_FCNTL_H

#include <sys/types.h>

#define O_RDONLY	0
#define O_WRONLY	1
#define O_RDWR		2
#define O_ACCMODE	3
#define O_TRUNC		0x10
#define O_CLOEXEC	0x20
#define O_EXCL		0x1000
#define O_CREAT		0x10000
#define O_APPEND	0x20000
#define O_NONBLOCK	0x40000		/* taken, and ignored */
#define O_NOCTTY	0
#define O_NOFOLLOW	0
#define O_DIRECTORY	0x80000

#define F_DUPFD		0
#define F_GETFD		1
#define F_SETFD		2
#define F_GETFL		3
#define F_SETFL		4
#define FD_CLOEXEC	1

int	open(const char*, int, ...) __asm__("_ape_open");
int	creat(const char*, mode_t);
int	fcntl(int, int, ...);

#endif
