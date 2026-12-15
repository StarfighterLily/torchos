/*
 * time.c: C's dates, UTC (time.h says why). Days and civil dates convert
 * by Howard Hinnant's algorithms (days_from_civil, civil_from_days),
 * proleptic Gregorian, any year. clock() is the process's CPU time from
 * its Tos, which the kernel brings up to date at each return to user
 * mode, in ticks.
 */
#include <time.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include "sys9.h"

static const char	*days[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char	*months[] = {"January", "February", "March", "April", "May", "June", "July", "August",
	"September", "October", "November", "December"};

/* days since 1970-01-01 of a year, a month 1-12 and a day of it */
static long long
daysfrom(long long y, int m, int d)
{
	long long era, yoe, doy, doe;

	y -= m <= 2;
	era = (y >= 0 ? y : y - 399) / 400;
	yoe = y - era * 400;
	doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

static int
leap(long long y)
{
	return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

struct tm*
gmtime_r(const time_t *t, struct tm *tm)
{
	long long z, era, doe, yoe, y, doy, mp, d, m, secs;

	z = *t / 86400;
	secs = *t % 86400;
	if(secs < 0){
		secs += 86400;
		z--;
	}
	tm->tm_wday = (z % 7 + 11) % 7;	/* 1970-01-01 was a Thursday */
	z += 719468;
	era = (z >= 0 ? z : z - 146096) / 146097;
	doe = z - era * 146097;
	yoe = (doe - doe/1460 + doe/36524 - doe/146096) / 365;
	y = yoe + era * 400;
	doy = doe - (365*yoe + yoe/4 - yoe/100);
	mp = (5*doy + 2) / 153;
	d = doy - (153*mp + 2)/5 + 1;
	m = mp < 10 ? mp + 3 : mp - 9;
	y += m <= 2;
	if(y - 1900 > 0x7fffffff || y - 1900 < -0x7fffffff){
		errno = EOVERFLOW;
		return NULL;
	}
	tm->tm_year = y - 1900;
	tm->tm_mon = m - 1;
	tm->tm_mday = d;
	tm->tm_yday = daysfrom(y, m, d) - daysfrom(y, 1, 1);
	tm->tm_hour = secs / 3600;
	tm->tm_min = secs / 60 % 60;
	tm->tm_sec = secs % 60;
	tm->tm_isdst = 0;
	tm->tm_gmtoff = 0;
	tm->tm_zone = "UTC";
	return tm;
}

struct tm*
localtime_r(const time_t *t, struct tm *tm)
{
	return gmtime_r(t, tm);
}

static struct tm	tmbuf;

struct tm*
gmtime(const time_t *t)
{
	return gmtime_r(t, &tmbuf);
}

struct tm*
localtime(const time_t *t)
{
	return gmtime_r(t, &tmbuf);
}

/* the fields as they are, out of range or not, as seconds; then the fields made right */
time_t
timegm(struct tm *tm)
{
	long long y, mon, t;
	time_t r;

	mon = tm->tm_mon;
	y = tm->tm_year + 1900LL + mon / 12;
	mon %= 12;
	if(mon < 0){
		mon += 12;
		y--;
	}
	t = daysfrom(y, mon + 1, 1) + tm->tm_mday - 1;
	t = t*86400 + tm->tm_hour*3600LL + tm->tm_min*60LL + tm->tm_sec;
	r = t;
	if(gmtime_r(&r, tm) == NULL)
		return -1;
	return r;
}

time_t
mktime(struct tm *tm)
{
	return timegm(tm);
}

double
difftime(time_t a, time_t b)
{
	return (double)a - (double)b;
}

clock_t
clock(void)
{
	unsigned long long c;

	if(_tos->cyclefreq == 0)
		return -1;
	c = _tos->ucycles + _tos->kcycles;
	return c / _tos->cyclefreq * CLOCKS_PER_SEC + c % _tos->cyclefreq * CLOCKS_PER_SEC / _tos->cyclefreq;
}

int
clock_gettime(clockid_t id, struct timespec *ts)
{
	long long ns;
	clock_t c;

	switch(id){
	case CLOCK_REALTIME:
	case CLOCK_MONOTONIC:	/* nsec doesn't go back unless the date is set */
		ns = _NSEC();
		break;
	case CLOCK_PROCESS_CPUTIME_ID:
		c = clock();
		ns = (long long)c * (1000000000 / CLOCKS_PER_SEC);
		break;
	default:
		errno = EINVAL;
		return -1;
	}
	ts->tv_sec = ns / 1000000000;
	ts->tv_nsec = ns % 1000000000;
	return 0;
}

int
nanosleep(const struct timespec *req, struct timespec *rem)
{
	long long ms;

	if(req->tv_nsec < 0 || req->tv_nsec >= 1000000000){
		errno = EINVAL;
		return -1;
	}
	ms = req->tv_sec * 1000LL + (req->tv_nsec + 999999) / 1000000;
	_SLEEP(ms);
	if(rem != NULL){
		rem->tv_sec = 0;
		rem->tv_nsec = 0;
	}
	return 0;
}

void
tzset(void)
{
}

/* ISO 8601's week of the year and the year it's in */
static int
isoweek(const struct tm *tm, long long *year)
{
	long long y;
	int wday, w, days;

	y = tm->tm_year + 1900LL;
	wday = (tm->tm_wday + 6) % 7;	/* Monday 0 */
	w = (tm->tm_yday - wday + 10) / 7;
	if(w < 1){
		y--;
		days = leap(y) ? 366 : 365;
		w = (tm->tm_yday + days - wday + 10) / 7;
	}else if(w > 52){
		days = leap(y) ? 366 : 365;
		if(tm->tm_yday - wday + 3 >= days){
			w = 1;
			y++;
		}
	}
	*year = y;
	return w;
}

size_t
strftime(char *s, size_t max, const char *f, const struct tm *tm)
{
	char buf[64];
	const char *p;
	size_t n, k;
	long long y;
	int h;

	n = 0;
	for(; *f != 0; f++){
		if(*f != '%'){
			if(n + 1 >= max)
				return 0;
			s[n++] = *f;
			continue;
		}
		f++;
		if(*f == 'E' || *f == 'O')
			f++;
		p = buf;
		buf[0] = 0;
		h = tm->tm_hour % 12 == 0 ? 12 : tm->tm_hour % 12;
		switch(*f){
		case 0:
			f--;
			break;
		case 'a': snprintf(buf, sizeof buf, "%.3s", days[tm->tm_wday % 7]); break;
		case 'A': p = days[tm->tm_wday % 7]; break;
		case 'b':
		case 'h': snprintf(buf, sizeof buf, "%.3s", months[tm->tm_mon % 12]); break;
		case 'B': p = months[tm->tm_mon % 12]; break;
		case 'c':
			snprintf(buf, sizeof buf, "%.3s %.3s %2d %02d:%02d:%02d %lld", days[tm->tm_wday % 7], months[tm->tm_mon % 12],
				tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec, tm->tm_year + 1900LL);
			break;
		case 'C': snprintf(buf, sizeof buf, "%02lld", (tm->tm_year + 1900LL) / 100); break;
		case 'd': snprintf(buf, sizeof buf, "%02d", tm->tm_mday); break;
		case 'D': snprintf(buf, sizeof buf, "%02d/%02d/%02lld", tm->tm_mon + 1, tm->tm_mday, (tm->tm_year + 1900LL) % 100); break;
		case 'e': snprintf(buf, sizeof buf, "%2d", tm->tm_mday); break;
		case 'F': snprintf(buf, sizeof buf, "%lld-%02d-%02d", tm->tm_year + 1900LL, tm->tm_mon + 1, tm->tm_mday); break;
		case 'g': isoweek(tm, &y); snprintf(buf, sizeof buf, "%02lld", y % 100); break;
		case 'G': isoweek(tm, &y); snprintf(buf, sizeof buf, "%lld", y); break;
		case 'H': snprintf(buf, sizeof buf, "%02d", tm->tm_hour); break;
		case 'I': snprintf(buf, sizeof buf, "%02d", h); break;
		case 'j': snprintf(buf, sizeof buf, "%03d", tm->tm_yday + 1); break;
		case 'k': snprintf(buf, sizeof buf, "%2d", tm->tm_hour); break;
		case 'l': snprintf(buf, sizeof buf, "%2d", h); break;
		case 'm': snprintf(buf, sizeof buf, "%02d", tm->tm_mon + 1); break;
		case 'M': snprintf(buf, sizeof buf, "%02d", tm->tm_min); break;
		case 'n': p = "\n"; break;
		case 'p': p = tm->tm_hour < 12 ? "AM" : "PM"; break;
		case 'r': snprintf(buf, sizeof buf, "%02d:%02d:%02d %s", h, tm->tm_min, tm->tm_sec, tm->tm_hour < 12 ? "AM" : "PM"); break;
		case 'R': snprintf(buf, sizeof buf, "%02d:%02d", tm->tm_hour, tm->tm_min); break;
		case 's': { struct tm t = *tm; snprintf(buf, sizeof buf, "%ld", (long)timegm(&t)); } break;
		case 'S': snprintf(buf, sizeof buf, "%02d", tm->tm_sec); break;
		case 't': p = "\t"; break;
		case 'T': snprintf(buf, sizeof buf, "%02d:%02d:%02d", tm->tm_hour, tm->tm_min, tm->tm_sec); break;
		case 'u': snprintf(buf, sizeof buf, "%d", tm->tm_wday == 0 ? 7 : tm->tm_wday); break;
		case 'U': snprintf(buf, sizeof buf, "%02d", (tm->tm_yday + 7 - tm->tm_wday) / 7); break;
		case 'V': snprintf(buf, sizeof buf, "%02d", isoweek(tm, &y)); break;
		case 'w': snprintf(buf, sizeof buf, "%d", tm->tm_wday); break;
		case 'W': snprintf(buf, sizeof buf, "%02d", (tm->tm_yday + 7 - (tm->tm_wday + 6) % 7) / 7); break;
		case 'x': snprintf(buf, sizeof buf, "%02d/%02d/%02lld", tm->tm_mon + 1, tm->tm_mday, (tm->tm_year + 1900LL) % 100); break;
		case 'X': snprintf(buf, sizeof buf, "%02d:%02d:%02d", tm->tm_hour, tm->tm_min, tm->tm_sec); break;
		case 'y': snprintf(buf, sizeof buf, "%02lld", (tm->tm_year + 1900LL) % 100); break;
		case 'Y': snprintf(buf, sizeof buf, "%lld", tm->tm_year + 1900LL); break;
		case 'z': p = "+0000"; break;
		case 'Z': p = "UTC"; break;
		case '%': p = "%"; break;
		default: snprintf(buf, sizeof buf, "%%%c", *f); break;
		}
		k = strlen(p);
		if(n + k >= max)
			return 0;
		memcpy(s + n, p, k);
		n += k;
	}
	if(n >= max)
		return 0;
	s[n] = 0;
	return n;
}

char*
asctime(const struct tm *tm)
{
	static char buf[64];

	snprintf(buf, sizeof buf, "%.3s %.3s%3d %02d:%02d:%02d %lld\n", days[tm->tm_wday % 7], months[tm->tm_mon % 12],
		tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec, tm->tm_year + 1900LL);
	return buf;
}

char*
ctime(const time_t *t)
{
	struct tm *tm;

	if((tm = localtime(t)) == NULL)
		return NULL;
	return asctime(tm);
}
