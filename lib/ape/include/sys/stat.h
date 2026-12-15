/*
 * sys/stat.h: a file's stat record (9P's) as POSIX's struct stat. stat
 * and fstat are libc's names for the raw record, so these have symbols of
 * their own (design.md, D17). There are no links: lstat is stat. Every
 * file is the owner's (uid and gid 0); the mode's other bits are 9P's.
 */
#ifndef _APE_SYS_STAT_H
#define _APE_SYS_STAT_H

#include <sys/types.h>
#include <time.h>

struct stat {
	dev_t	st_dev;
	ino_t	st_ino;
	mode_t	st_mode;
	nlink_t	st_nlink;
	uid_t	st_uid;
	gid_t	st_gid;
	dev_t	st_rdev;
	off_t	st_size;
	blksize_t	st_blksize;
	blkcnt_t	st_blocks;
	struct timespec	st_atim;
	struct timespec	st_mtim;
	struct timespec	st_ctim;
};
#define st_atime	st_atim.tv_sec
#define st_mtime	st_mtim.tv_sec
#define st_ctime	st_ctim.tv_sec

#define S_IFMT		0170000
#define S_IFDIR		0040000
#define S_IFCHR		0020000
#define S_IFIFO		0010000
#define S_IFREG		0100000
#define S_IFLNK		0120000
#define S_IFSOCK	0140000
#define S_IFBLK		0060000
#define S_ISDIR(m)	(((m) & S_IFMT) == S_IFDIR)
#define S_ISREG(m)	(((m) & S_IFMT) == S_IFREG)
#define S_ISCHR(m)	(((m) & S_IFMT) == S_IFCHR)
#define S_ISFIFO(m)	(((m) & S_IFMT) == S_IFIFO)
#define S_ISLNK(m)	0
#define S_ISSOCK(m)	0
#define S_ISBLK(m)	0

#define S_IRWXU		0700
#define S_IRUSR		0400
#define S_IWUSR		0200
#define S_IXUSR		0100
#define S_IRWXG		0070
#define S_IRGRP		0040
#define S_IWGRP		0020
#define S_IXGRP		0010
#define S_IRWXO		0007
#define S_IROTH		0004
#define S_IWOTH		0002
#define S_IXOTH		0001

int	stat(const char*, struct stat*) __asm__("_ape_stat");
int	fstat(int, struct stat*) __asm__("_ape_fstat");
int	lstat(const char*, struct stat*) __asm__("_ape_stat");
int	mkdir(const char*, mode_t);
int	chmod(const char*, mode_t);
int	fchmod(int, mode_t);
mode_t	umask(mode_t);

#endif
