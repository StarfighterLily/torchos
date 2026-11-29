#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * df [name...]: how full the Hearth file systems attached are, by their
 * names in #H, as their control files say (hearth(3)). In KB.
 */

enum {
	Kblock	= 4,		/* a Hearth block (docs/storage.md), in KB */
};

static Biobuf out;
static char *status;

/* a small file whole, with a 0 after; nil and the error string */
static char*
readfile(char *name)
{
	char *s, *p;
	long n, have;
	int fd;

	if((fd = open(name, OREAD)) < 0)
		return nil;
	s = nil;
	have = 0;
	do{
		if((p = realloc(s, have + 1024 + 1)) == nil)
			sysfatal("out of memory");
		s = p;
		n = read(fd, s + have, 1024);
		if(n > 0)
			have += n;
	}while(n > 0);
	close(fd);
	if(n < 0){
		free(s);
		return nil;
	}
	s[have] = 0;
	return s;
}

static void
df(char *name)
{
	char *file, *s, *p, *f[5];
	uvlong total, avail;
	char err[ERRMAX];

	if((file = smprint("#H/%s.ctl", name)) == nil)
		sysfatal("out of memory");
	s = readfile(file);
	free(file);
	p = s != nil ? strstr(s, "# blocks ") : nil;
	if(s != nil && (p == nil || tokenize(p, f, nelem(f)) < 5 || strcmp(f[3], "free") != 0))
		werrstr("no count of blocks in its control file");
	else if(s != nil){
		total = (uvlong)strtol(f[2], nil, 10)*Kblock;
		avail = (uvlong)strtol(f[4], nil, 10)*Kblock;
		Bprint(&out, "%-15s %10llu %10llu %10llu %3llu%%\n", name, total, total - avail, avail,
			total != 0 ? (100*(total - avail) + total/2)/total : 0);
		free(s);
		return;
	}
	errstr(err, sizeof err);
	Bflush(&out);
	fprint(2, "df: %s: %s\n", name, err);
	status = "errors";
	free(s);
}

void
main(int argc, char *argv[])
{
	char *s, *p, *q, *f[3];

	ARGBEGIN{
	default:
		fprint(2, "usage: df [name...]\n");
		exits("usage");
	}ARGEND
	Binit(&out, 1, OWRITE);
	Bprint(&out, "%-15s %10s %10s %10s %4s\n", "file system", "KB", "used", "free", "used");
	for(int i = 0; i < argc; i++)
		df(argv[i]);
	if(argc == 0){
		if((s = readfile("#H/ctl")) == nil)
			sysfatal("#H/ctl: %r");
		/* attach name file */
		for(p = s; *p != 0; p = q){
			if((q = strchr(p, '\n')) != nil)
				*q++ = 0;
			else
				q = p + strlen(p);
			if(tokenize(p, f, nelem(f)) >= 2 && strcmp(f[0], "attach") == 0)
				df(f[1]);
		}
	}
	Bterm(&out);
	exits(status);
}
