/*
 * sys/types.h: ape's types (docs/userland.md, "Libraries"; design.md, D17).
 * ape is a POSIX subset over Torch's libc for programs written elsewhere;
 * its headers are the only ones such a program includes. Sizes are LP64's,
 * as the compiler's on both architectures.
 */
#ifndef _APE_SYS_TYPES_H
#define _APE_SYS_TYPES_H

#include <stddef.h>

typedef long		ssize_t;
typedef long long	off_t;
typedef int		pid_t;
typedef unsigned int	mode_t;
typedef int		uid_t;
typedef int		gid_t;
typedef unsigned long long	ino_t;
typedef unsigned int	dev_t;
typedef unsigned int	nlink_t;
typedef long		time_t;
typedef long		clock_t;
typedef long		suseconds_t;
typedef long long	blkcnt_t;
typedef long		blksize_t;

#endif
