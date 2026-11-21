#include <u.h>
#include <libc.h>

/*
 * The date, for people, in UTC: time zones from /adm/timezone come with
 * the disk (docs/userland.md). Days to a date is Howard Hinnant's
 * civil_from_days, as the kernel monitor's date had it.
 */

static char *wdayname[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static char *monname[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

long
time(long *tp)
{
	long t;

	t = nsec() / 1000000000;
	if(tp != nil)
		*tp = t;
	return t;
}

Tm*
gmtime(vlong s)
{
	static Tm tm;
	vlong days, z, era, doe, yoe, doy, mp, y, sec;

	days = s / 86400;
	sec = s % 86400;
	if(sec < 0){
		sec += 86400;
		days--;
	}
	z = days + 719468;
	era = (z >= 0 ? z : z - 146096) / 146097;
	doe = z - era*146097;
	yoe = (doe - doe/1460 + doe/36524 - doe/146096) / 365;
	doy = doe - (365*yoe + yoe/4 - yoe/100);
	mp = (5*doy + 2) / 153;
	tm.mday = doy - (153*mp + 2)/5 + 1;
	tm.mon = (mp < 10 ? mp + 3 : mp - 9) - 1;
	y = yoe + era*400 + (tm.mon <= 1);
	tm.year = y;
	tm.hour = sec / 3600;
	tm.min = sec / 60 % 60;
	tm.sec = sec % 60;
	tm.wday = ((days + 4) % 7 + 7) % 7;
	/* days since 1 January: March-based doy shifted back by Jan and Feb */
	tm.yday = doy >= 306 ? doy - 306 : doy + 59 + ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0);
	return &tm;
}

char*
asctime(Tm *tm)
{
	static char buf[64];

	snprint(buf, sizeof buf, "%s %s %d %02d:%02d:%02d UTC %d\n", wdayname[tm->wday], monname[tm->mon],
		tm->mday, tm->hour, tm->min, tm->sec, tm->year);
	return buf;
}
