#include <u.h>
#include <libc.h>

/*
 * yesterday: a file as it was (docs/storage.md, "Reading the past";
 * yesterday(1)), Plan 9's. The snapshots are /n/ash/YYYY/MMDD (and
 * MMDD.1 for a second that day), each holding its tree at its own path,
 * so a file's past is the snapshot's directory and the file's whole name.
 *
 *	yesterday [-c | -d] [-n days] file ...
 *
 * The newest snapshot, or with -n the newest taken on or before that
 * many days ago (UTC days, as the snapshots are named). -d runs diff
 * between that and the file as it is; -c copies it back over the file.
 */

typedef struct Snap Snap;
struct Snap {
	char	name[32];
	long	day;		/* since 1970 */
	int	seq;
};

static char ash[] = "/n/ash";

static void
usage(void)
{
	fprint(2, "usage: yesterday [-c | -d] [-n days] file ...\n");
	exits("usage");
}

/* days since 1970-01-01 of a date (Howard Hinnant's days_from_civil) */
static long
days(long y, int m, int d)
{
	long era, yoe, doy, doe;

	y -= m <= 2;
	era = (y >= 0 ? y : y-399) / 400;
	yoe = y - era*400;
	doy = (153*(m + (m > 2 ? -3 : 9)) + 2)/5 + d - 1;
	doe = yoe*365 + yoe/4 - yoe/100 + doy;
	return era*146097 + doe - 719468;
}

static int
digits(char *s, int n)
{
	int i;

	for(i = 0; i < n; i++)
		if(s[i] < '0' || s[i] > '9')
			return 0;
	return 1;
}

static int
bydate(const void *a, const void *b)
{
	const Snap *x, *y;

	x = a;
	y = b;
	if(x->day != y->day)
		return x->day < y->day ? -1 : 1;
	return x->seq - y->seq;
}

/* every snapshot named as a date, oldest first */
static Snap*
snaps(int *np)
{
	Dir *yd, *dd;
	Snap *s, *ns;
	char *p;
	long ny, nd, i, j;
	int fd, n, m, d;

	if((fd = open(ash, OREAD)) < 0)
		sysfatal("%s: %r", ash);
	ny = dirread(fd, &yd);
	close(fd);
	if(ny < 0)
		sysfatal("%s: %r", ash);
	s = nil;
	n = 0;
	for(i = 0; i < ny; i++){
		if(strlen(yd[i].name) != 4 || !digits(yd[i].name, 4))
			continue;
		if((p = smprint("%s/%s", ash, yd[i].name)) == nil || (fd = open(p, OREAD)) < 0)
			sysfatal("%s/%s: %r", ash, yd[i].name);
		free(p);
		nd = dirread(fd, &dd);
		close(fd);
		for(j = 0; j < nd; j++){
			p = dd[j].name;
			if(strlen(p) < 4 || !digits(p, 4) || (p[4] != 0 && (p[4] != '.' || !digits(p+5, 1))))
				continue;
			m = (p[0]-'0')*10 + p[1]-'0';
			d = (p[2]-'0')*10 + p[3]-'0';
			if(m < 1 || m > 12 || d < 1 || d > 31)
				continue;
			if((ns = realloc(s, (n+1) * sizeof *s)) == nil)
				sysfatal("%r");
			s = ns;
			snprint(s[n].name, sizeof s[n].name, "%s/%s", yd[i].name, p);
			s[n].day = days(atoi(yd[i].name), m, d);
			s[n].seq = p[4] == '.' ? atoi(p+5) : 0;
			n++;
		}
		free(dd);
	}
	free(yd);
	qsort(s, n, sizeof *s, bydate);
	*np = n;
	return s;
}

/* the file's whole name, with no . or .. in it */
static char*
fullname(char *file)
{
	char wd[1024], *p, *f[256], *out;
	int fd, n, k, i;

	if(file[0] == '/')
		p = strdup(file);
	else{
		if((fd = open(".", OREAD)) < 0 || fd2path(fd, wd, sizeof wd) < 0)
			sysfatal("the current directory: %r");
		close(fd);
		p = smprint("%s/%s", wd, file);
	}
	if(p == nil || (out = malloc(strlen(p) + 2)) == nil)
		sysfatal("%r");
	n = getfields(p, f, nelem(f), 1, "/");
	k = 0;
	for(i = 0; i < n; i++){
		if(f[i][0] == 0 || strcmp(f[i], ".") == 0)
			continue;
		if(strcmp(f[i], "..") == 0){
			if(k > 0)
				k--;
			continue;
		}
		f[k++] = f[i];
	}
	out[0] = 0;
	for(i = 0; i < k; i++){
		strcat(out, "/");
		strcat(out, f[i]);
	}
	if(k == 0)
		strcpy(out, "/");
	free(p);
	return out;
}

static char*
run(char *prog, char *a, char *b)
{
	char *argv[4];
	Waitmsg *w;
	static char status[ERRMAX];

	switch(fork()){
	case -1:
		sysfatal("fork: %r");
	case 0:
		argv[0] = prog;
		argv[1] = a;
		argv[2] = b;
		argv[3] = nil;
		exec(smprint("/bin/%s", prog), argv);
		sysfatal("exec %s: %r", prog);
	}
	if((w = wait()) == nil)
		sysfatal("wait: %r");
	strecpy(status, status + sizeof status, w->msg);
	free(w);
	return status;
}

void
main(int argc, char **argv)
{
	char *file, *old, *err;
	Snap *s;
	long ago, target;
	int ns, i, cflag, dflag;
	Dir d;

	cflag = dflag = 0;
	ago = -1;
	ARGBEGIN{
	case 'c':
		cflag = 1;
		break;
	case 'd':
		dflag = 1;
		break;
	case 'n':
		ago = atoi(EARGF(usage()));
		if(ago < 0)
			usage();
		break;
	default:
		usage();
	}ARGEND
	if(argc < 1 || (cflag && dflag))
		usage();
	s = snaps(&ns);
	i = ns - 1;
	if(ago >= 0){
		target = time(nil) / 86400 - ago;
		while(i >= 0 && s[i].day > target)
			i--;
	}
	if(i < 0)
		sysfatal(ago >= 0 ? "no snapshot that old" : "no snapshots");
	err = nil;
	for(; argc > 0; argc--, argv++){
		file = fullname(argv[0]);
		if((old = smprint("%s/%s%s", ash, s[i].name, file)) == nil)
			sysfatal("%r");
		if(dirstat(old, &d) < 0){
			fprint(2, "yesterday: %s: not in %s\n", file, s[i].name);
			err = "not found";
		}else if(dflag){
			print("diff %s %s\n", old, file);
			if(*run("diff", old, file) != 0)
				err = "diff";
		}else if(cflag){
			if(*run("cp", old, file) != 0)
				err = "cp";
		}else
			print("%s\n", old);
		free(old);
		free(file);
	}
	exits(err);
}
