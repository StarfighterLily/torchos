#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * The kernel monitor: a command line inside the kernel, standing where
 * process 1 will (N3). It reads lines from the console as a program would,
 * through the line discipline, and its commands show the kernel's side of
 * what #c will serve as files: cons, consctl, kbd, time, kmesg, sysstat.
 * It goes when there is an rc to take its place.
 */

enum {
	Maxarg	= 16,
};

typedef struct Cmd Cmd;
struct Cmd {
	char	*name;
	void	(*f)(int, char**);
	char	*help;
};

static void
mprint(const char *fmt, ...)
{
	char buf[256];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprint(buf, sizeof buf, fmt, ap);
	va_end(ap);
	conswrite(buf, n);
}

static int
number(char *s, int def)
{
	int n;

	if(s == nil || *s < '0' || *s > '9')
		return def;
	for(n = 0; *s >= '0' && *s <= '9' && n < 100000; s++)
		n = n*10 + (*s - '0');
	return n;
}

static void
echo(int argc, char **argv)
{
	for(int i = 1; i < argc; i++)
		mprint("%s%s", argv[i], i < argc-1 ? " " : "");
	mprint("\n");
}

static void
kmesg(int argc, char **argv)
{
	char buf[128];
	long n;
	u64 off;

	USED(argc);
	USED(argv);
	for(off = 0; (n = kmesgread(buf, sizeof buf, off)) > 0; off += n)
		conswrite(buf, n);
}

static void
last(int argc, char **argv)
{
	char *s;
	usize n;

	USED(argc);
	USED(argv);
	s = lastlog(&n);
	for(usize i = 0; i < n; i += 128)
		conswrite(s + i, n - i < 128 ? n - i : 128);
}

/* seconds, nanoseconds, ticks and their rate: what #c/time reads as */
static void
time(int argc, char **argv)
{
	vlong ns;

	USED(argc);
	USED(argv);
	ns = nsec();
	mprint("%lld %lld %llu %d\n", ns / 1000000000, ns, ticks, HZ);
}

/* the date of a count of seconds, in UTC (days to a date: Howard Hinnant's civil_from_days) */
static void
date(int argc, char **argv)
{
	static char *wday[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
	static char *mon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	vlong s, days, z, era, doe, yoe, doy, mp, y;
	int d, mo, sec;

	USED(argc);
	USED(argv);
	s = nsec() / 1000000000;
	days = s / 86400;
	sec = s % 86400;
	z = days + 719468;
	era = z / 146097;
	doe = z - era*146097;
	yoe = (doe - doe/1460 + doe/36524 - doe/146096) / 365;
	doy = doe - (365*yoe + yoe/4 - yoe/100);
	mp = (5*doy + 2) / 153;
	d = doy - (153*mp + 2)/5 + 1;
	mo = mp < 10 ? mp + 3 : mp - 9;
	y = yoe + era*400 + (mo <= 2);
	mprint("%s %s %d %02d:%02d:%02d UTC %lld\n", wday[(days + 4) % 7], mon[mo-1], d,
		sec / 3600, sec / 60 % 60, sec % 60, y);
}

static void
sysstat(int argc, char **argv)
{
	USED(argc);
	USED(argv);
	mprint("cpu 0 interrupts %llu ticks %llu idle %llu switches %llu\n", m->intr, m->ticks, m->idle, m->cs);
	mprint("memory %lu pages %lu free\n", pagestotal(), pagesfree());
}

/* with words, write them to consctl; with none, read it */
static void
consctl(int argc, char **argv)
{
	char buf[64], *err;
	int n;

	if(argc == 1){
		n = ttyctlread(buf, sizeof buf);
		conswrite(buf, n);
		return;
	}
	n = 0;
	for(int i = 1; i < argc; i++)
		n += snprint(buf + n, sizeof buf - n, "%s%s", i > 1 ? " " : "", argv[i]);
	err = ttyctl(buf);
	if(err != nil)
		mprint("consctl: %s\n", err);
}

/* show the next n events from #c/kbd; the keyboard is the reader's meanwhile, not the console's */
static void
kbd(int argc, char **argv)
{
	char buf[32];
	int n;

	kbdopen();
	for(n = number(argc > 1 ? argv[1] : nil, 10); n > 0; n--)
		conswrite(buf, kbdread(buf, sizeof buf));
	kbdclose();
}

static void
mouse(int argc, char **argv)
{
	char buf[64];
	int n;

	/* without each line's last field: the time, which no transcript could hold */
	for(n = number(argc > 1 ? argv[1] : nil, 1); n > 0; n--){
		mouseread(buf, sizeof buf);
		conswrite(buf, 3*12);
		mprint("\n");
	}
}

/* read characters as they are typed, unechoed, and show each one's number; q ends it */
static void
raw(int argc, char **argv)
{
	char buf[UTFmax];
	long n;

	USED(argc);
	USED(argv);
	ttyctl("rawon");
	for(;;){
		n = ttyread(buf, sizeof buf);
		if(n <= 0 || buf[0] == 'q')
			break;
		for(long i = 0; i < n; i++)
			mprint("%02x%s", (uchar)buf[i], i < n-1 ? " " : "\n");
	}
	ttyctl("rawoff");
}

static void
test(int argc, char **argv)
{
	if(argc != 2){
		mprint("usage: test name\n");
		return;
	}
	kerneltest(argv[1]);
}

static void
ps(int argc, char **argv)
{
	USED(argc);
	USED(argv);
	procdump();
}

static void
reboot(int argc, char **argv)
{
	USED(argc);
	USED(argv);
	archreset();
}

static void
quit(int argc, char **argv)
{
	USED(argc);
	USED(argv);
	archexit(0);
	print("torch: halted\n");
	archhalt();
}

static void help(int, char**);

static Cmd cmds[] = {
	{"help",	help,	"this list"},
	{"echo",	echo,	"print its arguments"},
	{"time",	time,	"seconds and nanoseconds since 1970, ticks since boot, ticks a second"},
	{"date",	date,	"the time, for people"},
	{"sysstat",	sysstat, "interrupts, ticks, switches and memory"},
	{"ps",		ps,	"the processes"},
	{"kmesg",	kmesg,	"what the kernel has printed"},
	{"lastlog",	last,	"what it printed the boot before, if memory kept it"},
	{"consctl",	consctl, "read the console's settings, or set one: rawon rawoff, echo on|off, history on|off"},
	{"raw",		raw,	"show keys as they come, unechoed, until q"},
	{"kbd",		kbd,	"show the next n key events (10)"},
	{"mouse",	mouse,	"show the next n changes of the pointer (1)"},
	{"test",	test,	"run a kernel self-test by name"},
	{"reboot",	reboot,	"restart the machine"},
	{"exit",	quit,	"stop: leave the virtual machine, or halt"},
};

static void
help(int argc, char **argv)
{
	USED(argc);
	USED(argv);
	for(Cmd *c = cmds; c < cmds + nelem(cmds); c++)
		mprint("%-8s %s\n", c->name, c->help);
}

noreturn void
monitor(void)
{
	static char line[4096];
	char *argv[Maxarg], *p;
	int argc;
	long n;
	Cmd *c;

	for(;;){
		conswrite("% ", 2);
		n = ttyread(line, sizeof line - 1);
		if(n < 0)
			continue;
		if(n == 0 || line[n-1] != '\n')
			mprint("\n");		/* Ctrl+D: nothing here to end */
		line[n] = 0;
		argc = 0;
		for(p = line; argc < Maxarg; ){
			while(*p == ' ' || *p == '\t' || *p == '\n')
				*p++ = 0;
			if(*p == 0)
				break;
			argv[argc++] = p;
			while(*p != 0 && *p != ' ' && *p != '\t' && *p != '\n')
				p++;
		}
		*p = 0;		/* words past the last one that fits are dropped */
		if(argc == 0)
			continue;
		for(c = cmds; c < cmds + nelem(cmds); c++)
			if(strcmp(argv[0], c->name) == 0)
				break;
		if(c == cmds + nelem(cmds))
			mprint("%s: no such command\n", argv[0]);
		else
			c->f(argc, argv);
	}
}
