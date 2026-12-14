#include <u.h>
#include <libc.h>

/*
 * cron: commands run at the times a table says (cron(8); docs/userland.md,
 * "Startup"). The tables are /lib/cron, the system's, and /adm/cron, the
 * owner's; each line is
 *
 *	minute hour day-of-month month day-of-week command
 *
 * in UTC (there are no time zones yet), each field *, a number, a range
 * a-b, either with /n for every nth, or a list of those with commas;
 * days of the week from 0, Sunday. The command is run by rc -c.
 *
 * The tables are read again at each look at the clock, which is at each
 * minute's start, and at least every ten seconds, so that a clock set
 * forward (timesync, or a test writing /dev/time) is seen soon. A job is
 * run once at a look if any minute since the last look, up to a day
 * back, is one of its: a daily job missed by a clock set forward a day
 * still runs, once. A clock set back runs nothing until it passes where
 * it was.
 */

enum {
	Maxline	= 1024,
	Maxjobs	= 128,
	Look	= 10,		/* seconds between looks, at most */
	Catchup	= 24*60,	/* minutes */
};

typedef struct Job Job;
struct Job {
	uvlong	min;		/* bit n: minute n */
	u32	hour;
	u32	mday;
	u16	mon;		/* bit 0: January */
	u8	wday;
	char	*cmd;
	int	due;
};

static char *tables[] = { "/lib/cron", "/adm/cron" };
static Job jobs[Maxjobs];
static int njob;
static u32 vers[nelem(tables)];	/* each table's qid version when last said wrong */
static int said[nelem(tables)];

/* one field into bits lo..hi: 0, or -1 if it's wrong */
static int
field(char *s, int lo, int hi, uvlong *bits)
{
	char *f[64], *p, *e;
	long a, b, step;
	int i, n;

	*bits = 0;
	n = getfields(s, f, nelem(f), 0, ",");
	for(i = 0; i < n; i++){
		step = 1;
		if((p = strchr(f[i], '/')) != nil){
			*p++ = 0;
			step = strtol(p, &e, 10);
			if(*e != 0 || e == p || step < 1)
				return -1;
		}
		if(strcmp(f[i], "*") == 0){
			a = lo;
			b = hi;
		}else{
			a = strtol(f[i], &e, 10);
			if(e == f[i])
				return -1;
			b = a;
			if(*e == '-'){
				p = e+1;
				b = strtol(p, &e, 10);
				if(e == p)
					return -1;
			}else if(p != nil)
				b = hi;		/* 5/15: from 5, every 15th */
			if(*e != 0 || a < lo || b > hi || a > b)
				return -1;
		}
		for(; a <= b; a += step)
			*bits |= 1ULL << (a - lo);
	}
	return n > 0 ? 0 : -1;
}

static int
parse(char *line, Job *j)
{
	char *f[6], *p;
	uvlong b;
	int i;

	/* five fields, then the command as it is */
	p = line;
	for(i = 0; i < 5; i++){
		while(*p == ' ' || *p == '\t')
			p++;
		if(*p == 0)
			return -1;
		f[i] = p;
		while(*p != 0 && *p != ' ' && *p != '\t')
			p++;
		if(*p != 0)
			*p++ = 0;
	}
	while(*p == ' ' || *p == '\t')
		p++;
	if(*p == 0)
		return -1;
	f[5] = p;
	if(field(f[0], 0, 59, &j->min) < 0)
		return -1;
	if(field(f[1], 0, 23, &b) < 0)
		return -1;
	j->hour = b;
	if(field(f[2], 1, 31, &b) < 0)
		return -1;
	j->mday = b;
	if(field(f[3], 1, 12, &b) < 0)
		return -1;
	j->mon = b;
	if(field(f[4], 0, 6, &b) < 0)
		return -1;
	j->wday = b;
	j->cmd = f[5];
	return 0;
}

/* the tables, read again; a line that's wrong is said once for each version of its table */
static void
readtables(void)
{
	static char *bufs[nelem(tables)];
	char *lines[Maxjobs*2], *p;
	int t, fd, n, k, i, wrong;
	Dir d;

	njob = 0;
	for(t = 0; t < (int)nelem(tables); t++){
		free(bufs[t]);
		bufs[t] = nil;
		if((fd = open(tables[t], OREAD)) < 0)
			continue;
		if(dirfstat(fd, &d) < 0 || (bufs[t] = malloc(d.length + 1)) == nil){
			close(fd);
			continue;
		}
		for(n = 0; n < d.length && (k = read(fd, bufs[t] + n, d.length - n)) > 0; n += k)
			;
		close(fd);
		bufs[t][n] = 0;
		wrong = said[t] && vers[t] == d.qid.vers;
		vers[t] = d.qid.vers;
		said[t] = 0;
		n = getfields(bufs[t], lines, nelem(lines), 0, "\n");
		for(i = 0; i < n; i++){
			for(p = lines[i]; *p == ' ' || *p == '\t'; p++)
				;
			if(*p == 0 || *p == '#')
				continue;
			if(njob == Maxjobs || parse(p, &jobs[njob]) < 0){
				if(!wrong)
					fprint(2, "cron: %s:%d: %s\n", tables[t], i+1,
						njob == Maxjobs ? "too many jobs" : "bad line");
				said[t] = 1;
				continue;
			}
			njob++;
		}
	}
}

static int
matches(Job *j, Tm *tm)
{
	return (j->min >> tm->min & 1) && (j->hour >> tm->hour & 1) && (j->mday >> (tm->mday-1) & 1) &&
		(j->mon >> tm->mon & 1) && (j->wday >> tm->wday & 1);
}

static void
run(Job *j)
{
	char *args[4];

	switch(rfork(RFPROC|RFFDG|RFNOWAIT|RFNOTEG)){
	case -1:
		fprint(2, "cron: %s: %r\n", j->cmd);
		return;
	case 0:
		close(0);
		open("/dev/null", OREAD);
		args[0] = "rc";
		args[1] = "-c";
		args[2] = j->cmd;
		args[3] = nil;
		exec("/bin/rc", args);
		fprint(2, "cron: /bin/rc: %r\n");
		exits("exec");
	}
}

/* the minutes after last up to now, each job run once if any is one of its */
static void
look(long last, long now)
{
	long m;
	int i;

	if(now - last > Catchup)
		last = now - Catchup;
	readtables();
	for(i = 0; i < njob; i++)
		jobs[i].due = 0;
	for(m = last + 1; m <= now; m++)
		for(i = 0; i < njob; i++)
			if(!jobs[i].due && matches(&jobs[i], gmtime((vlong)m * 60)))
				jobs[i].due = 1;
	for(i = 0; i < njob; i++)
		if(jobs[i].due)
			run(&jobs[i]);
}

void
main(int argc, char **argv)
{
	long last, now, t, s;

	ARGBEGIN{
	default:
		fprint(2, "usage: cron\n");
		exits("usage");
	}ARGEND
	if(argc != 0){
		fprint(2, "usage: cron\n");
		exits("usage");
	}
	readtables();
	last = time(nil) / 60;
	for(;;){
		t = time(nil);
		s = 60 - t % 60;
		if(s > Look)
			s = Look;
		sleep(s * 1000);
		now = time(nil) / 60;
		if(now < last)
			last = now;	/* set back: wait for it to pass */
		else if(now > last){
			look(last, now);
			last = now;
		}
	}
}
