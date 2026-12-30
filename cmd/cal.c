#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * cal [month] [year]: a month's calendar, or a year's (cal(1)), as V6's
 * and Plan 9's: one number over 12 is a year. September 1752 is short,
 * as it was in Britain and its colonies: the 2nd was a Wednesday by the
 * Julian calendar, and the day after it, by the Gregorian, the 14th.
 */

enum {
	Width	= 20,		/* a month's: seven days of two columns, a blank between */
	Gap	= 3,		/* between a year's months, three to a row */
	Weeks	= 6,		/* as many lines as a month can have */
	Linemax	= 3*(Width + Gap) + 1,
};

static char *months[] = {
	"January", "February", "March", "April", "May", "June",
	"July", "August", "September", "October", "November", "December",
};

static Biobuf out;

static void
usage(void)
{
	fprint(2, "usage: cal [month] [year]\n");
	exits("usage");
}

static int
julian(int y, int m, int d)
{
	return y < 1752 || (y == 1752 && (m < 9 || (m == 9 && d < 14)));
}

static int
monthdays(int y, int m)
{
	static char n[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

	if(m == 2 && y%4 == 0 && (y < 1752 || y%100 != 0 || y%400 == 0))
		return 29;
	return n[m-1];
}

/* 0 for Sunday: Zeller's congruence, for either calendar */
static int
weekday(int y, int m, int d)
{
	int c, old;

	old = julian(y, m, d);
	if(m < 3){
		m += 12;
		y--;
	}
	c = old ? 5 : y/400 - y/100;
	return (d + 13*(m+1)/5 + y + y/4 + c + 6) % 7;
}

/* the month's weeks, each at its column in line */
static void
layout(int y, int m, char line[Weeks][Linemax], int col)
{
	int d, w, wd;
	char *p;

	w = 0;
	wd = weekday(y, m, 1);
	for(d = 1; d <= monthdays(y, m); d++){
		if(y == 1752 && m == 9 && d == 3)
			d = 14;
		p = &line[w][col + 3*wd];
		if(d >= 10)
			p[0] = '0' + d/10;
		p[1] = '0' + d%10;
		if(++wd == 7){
			wd = 0;
			w++;
		}
	}
}

/* without the blanks at its end */
static void
putline(char *s, int n)
{
	while(n > 0 && s[n-1] == ' ')
		n--;
	Bwrite(&out, s, n);
	Bputc(&out, '\n');
}

static void
center(char *line, char *s, int col, int width)
{
	int n;

	n = strlen(s);
	memmove(line + col + (width - n)/2, s, n);
}

/* n months from m, side by side; the year in their titles if there's one */
static void
row(int y, int m, int n)
{
	char title[Linemax], days[Linemax], line[Weeks][Linemax], buf[32];
	int i, w;

	memset(title, ' ', sizeof title);
	memset(days, ' ', sizeof days);
	memset(line, ' ', sizeof line);
	for(i = 0; i < n; i++){
		if(n == 1)
			snprint(buf, sizeof buf, "%s %d", months[m-1], y);
		else
			snprint(buf, sizeof buf, "%s", months[m-1+i]);
		center(title, buf, i*(Width + Gap), Width);
		memmove(days + i*(Width + Gap), "Su Mo Tu We Th Fr Sa", Width);
		layout(y, m + i, line, i*(Width + Gap));
	}
	putline(title, Linemax);
	putline(days, Linemax);
	for(w = 0; w < Weeks; w++)
		putline(line[w], Linemax);
}

/* a number from 1 to max, or -1 */
static int
number(char *s, int max)
{
	int n;

	n = 0;
	for(; *s >= '0' && *s <= '9' && n <= max; s++)
		n = n*10 + *s - '0';
	return *s == 0 && n >= 1 && n <= max ? n : -1;
}

/* 1 to 12: a number, or a month's name in any case, or three letters or more of its start; -1 if it isn't one */
static int
month(char *s)
{
	int m, i, c;

	if(*s >= '0' && *s <= '9')
		return number(s, 12);
	if(strlen(s) < 3)
		return -1;
	for(m = 0; m < 12; m++){
		for(i = 0; s[i] != 0; i++){
			c = months[m][i];
			if(c == 0 || (s[i] | 0x20) != (c | 0x20))
				break;
		}
		if(s[i] == 0)
			return m+1;
	}
	return -1;
}

void
main(int argc, char *argv[])
{
	char title[Linemax], buf[16];
	Tm *tm;
	int m, y;

	ARGBEGIN{
	default:
		usage();
	}ARGEND
	if(argc > 2)
		usage();
	m = y = 0;
	if(argc == 2){
		m = month(argv[0]);
		y = number(argv[1], 9999);
	}else if(argc == 1 && (m = month(argv[0])) < 0){
		m = 0;
		y = number(argv[0], 9999);
	}
	if(m < 0 || y < 0){
		fprint(2, "cal: a month is 1 to 12 or its name, a year 1 to 9999\n");
		exits("bad date");
	}
	tm = gmtime(time(nil));
	if(argc == 0)
		m = tm->mon + 1;
	if(y == 0)
		y = tm->year;
	Binit(&out, 1, OWRITE);
	if(m != 0)
		row(y, m, 1);
	else{
		memset(title, ' ', sizeof title);
		snprint(buf, sizeof buf, "%d", y);
		center(title, buf, 0, 3*Width + 2*Gap);
		putline(title, Linemax);
		for(m = 1; m <= 12; m += 3){
			Bputc(&out, '\n');
			row(y, m, 3);
		}
	}
	if(Bterm(&out) < 0)
		sysfatal("write: %r");
	exits(nil);
}
