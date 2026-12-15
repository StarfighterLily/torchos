/*
 * time.h. Local time is UTC: Torch's libc has no time zones yet. gmtime
 * and asctime are libc's names for its own Tm, so POSIX's have symbols of
 * their own (design.md, D17). clock() is the process's CPU time, from the
 * cycles the kernel counts in its Tos.
 */
#ifndef _APE_TIME_H
#define _APE_TIME_H

#include <stddef.h>
#include <sys/types.h>

#define CLOCKS_PER_SEC	1000000L

#define CLOCK_REALTIME	0
#define CLOCK_MONOTONIC	1
#define CLOCK_PROCESS_CPUTIME_ID	2
typedef int	clockid_t;

struct tm {
	int	tm_sec;
	int	tm_min;
	int	tm_hour;
	int	tm_mday;
	int	tm_mon;
	int	tm_year;	/* since 1900 */
	int	tm_wday;
	int	tm_yday;
	int	tm_isdst;
	long	tm_gmtoff;
	const char	*tm_zone;
};

struct timespec {
	time_t	tv_sec;
	long	tv_nsec;
};

time_t	time(time_t*);
clock_t	clock(void);
double	difftime(time_t, time_t);
time_t	mktime(struct tm*);
time_t	timegm(struct tm*);
struct tm*	gmtime(const time_t*) __asm__("_ape_gmtime");
struct tm*	localtime(const time_t*);
struct tm*	gmtime_r(const time_t*, struct tm*);
struct tm*	localtime_r(const time_t*, struct tm*);
char*	asctime(const struct tm*) __asm__("_ape_asctime");
char*	ctime(const time_t*);
size_t	strftime(char*, size_t, const char*, const struct tm*);
int	clock_gettime(clockid_t, struct timespec*);
int	nanosleep(const struct timespec*, struct timespec*);
void	tzset(void);

#endif
