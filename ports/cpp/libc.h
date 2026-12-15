/*
 * libc.h for Plan 9's cpp (third_party/cpp): Torch's libc.h, found by a
 * path this file's name doesn't hide (the build puts lib/libc on the
 * include path), and what else of Plan 9's libc cpp wants that Torch's
 * hasn't, or has differently: ctime, getwd, strncpy, strtok, atol, ulong,
 * and a dirfstat that returns the Dir it allocates where Torch's fills
 * the caller's, which therefore has another name here, as plan9port's
 * libc.h renames what differs. The functions are ports/cpp/plan9.c's.
 */
#include <include/libc.h>

typedef unsigned long	ulong;

char*	ctime(long);
char*	getwd(char*, int);
char*	strncpy(char*, const char*, usize);
char*	strtok(char*, const char*);
long	atol(const char*);

#define dirfstat	cppdirfstat
Dir*	cppdirfstat(int);
