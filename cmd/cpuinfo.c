#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * cpuinfo: what the CPUs are (/dev/cputype, #P), which of them run
 * (/dev/cpus), and how busy each was in half a second: /dev/sysstat's
 * ticks, read twice, since its counts can be set back to nothing.
 */

enum {
	Maxcpu	= 64,
	Samplems = 500,
	Column	= 72,	/* the features are folded before it */
};

static Biobuf out;
static uvlong ticks[2][Maxcpu], idle[2][Maxcpu];

static uvlong
number(char *s)
{
	uvlong n;

	for(n = 0; *s >= '0' && *s <= '9'; s++)
		n = n*10 + *s - '0';
	return n;
}

/* sysstat's cpu lines: cpu N, then each count's name before it */
static void
readticks(int k)
{
	Biobuf *in;
	char *line, *f[32];
	int n, i, cpu;

	if((in = Bopen("/dev/sysstat", OREAD)) == nil)
		return;
	while((line = Brdstr(in, '\n', 1)) != nil){
		n = getfields(line, f, nelem(f), 1, " ");
		if(n > 2 && strcmp(f[0], "cpu") == 0 && (cpu = atoi(f[1])) >= 0 && cpu < Maxcpu)
			for(i = 2; i+1 < n; i++){
				if(strcmp(f[i], "ticks") == 0)
					ticks[k][cpu] = number(f[i+1]);
				else if(strcmp(f[i], "idle") == 0)
					idle[k][cpu] = number(f[i+1]);
			}
		free(line);
	}
	Bterm(in);
}

static void
features(char *s)
{
	char *f[64];
	int n, i, col;

	n = getfields(s, f, nelem(f), 1, " ");
	Bprint(&out, "%s", n > 0 ? f[0] : "");
	col = n > 0 ? strlen(f[0]) : 0;
	for(i = 1; i < n; i++){
		if(col + 1 + (int)strlen(f[i]) >= Column){
			Bprint(&out, "\n\t");
			col = 8;
		}else{
			Bputc(&out, ' ');
			col++;
		}
		Bprint(&out, "%s", f[i]);
		col += strlen(f[i]);
	}
	Bputc(&out, '\n');
}

void
main(int argc, char *argv[])
{
	Biobuf *in;
	char *line, *f[4];
	uvlong t, i;
	int n, cpu;

	ARGBEGIN{
	default:
		argc = 1;
	}ARGEND
	if(argc != 0){
		fprint(2, "usage: cpuinfo\n");
		exits("usage");
	}
	Binit(&out, 1, OWRITE);
	if((in = Bopen("/dev/cputype", OREAD)) == nil)
		sysfatal("/dev/cputype: %r");
	while((line = Brdstr(in, '\n', 1)) != nil){
		if(strncmp(line, "features", 8) == 0)
			features(line);
		else
			Bprint(&out, "%s\n", line);
		free(line);
	}
	Bterm(in);

	readticks(0);
	sleep(Samplems);
	readticks(1);
	if((in = Bopen("/dev/cpus", OREAD)) == nil)
		sysfatal("/dev/cpus: %r");
	while((line = Brdstr(in, '\n', 1)) != nil){
		Bprint(&out, "%s", line);
		n = getfields(line, f, nelem(f), 1, " ");
		if(n > 1 && strcmp(f[0], "cpu") == 0 && (cpu = atoi(f[1])) >= 0 && cpu < Maxcpu && ticks[1][cpu] > ticks[0][cpu]){
			t = ticks[1][cpu] - ticks[0][cpu];
			i = idle[1][cpu] > idle[0][cpu] ? idle[1][cpu] - idle[0][cpu] : 0;
			Bprint(&out, " busy %llu%%", i < t ? (t - i) * 100 / t : 0);
		}
		Bputc(&out, '\n');
		free(line);
	}
	Bterm(in);
	Bterm(&out);
	exits(nil);
}
