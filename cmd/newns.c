#include <u.h>
#include <libc.h>

/*
 * newns [-a] [-n file] [command [arg...]]: run a command, or a shell, in
 * a namespace made from a file of bind and mount commands (newns(1)),
 * /lib/namespace if none is named: a clean one, or with -a a copy of the
 * one there is, added to.
 *
 * A clean namespace's / is the process's own, the boot image's, which on
 * a machine whose root is a disk isn't the tree there was (init binds the
 * disk's there). So what's bound at / is bound again first, and /bin made
 * a union as init makes it; /proc/n/ns says what that was. A file that
 * binds something at / itself, as what ns prints does, is left to it.
 */

enum {
	Nsmax	= 64*1024,	/* the library reads no more of a file either */
};

static void
usage(void)
{
	fprint(2, "usage: newns [-a] [-n file] [command [arg...]]\n");
	exits("usage");
}

/* the whole of a file, or nil if it can't be opened */
static char*
readall(char *name)
{
	char *buf;
	long n, k;
	int fd;

	if((fd = open(name, OREAD)) < 0)
		return nil;
	if((buf = malloc(Nsmax + 1)) == nil)
		sysfatal("no memory");
	n = 0;
	while((k = read(fd, buf + n, Nsmax + 1 - n)) > 0)
		if((n += k) > Nsmax)
			sysfatal("%s: more than %d bytes", name, Nsmax);
	if(k < 0)
		sysfatal("%s: %r", name);
	close(fd);
	buf[n] = 0;
	return buf;
}

/* one of the commands that make what's at / */
typedef struct Line Line;
struct Line {
	int	mount;		/* a mount, else a bind */
	int	flag;
	char	*new;
	char	*spec;
};

/*
 * The binds and mounts at / among a namespace's commands. Only those of
 * # names, unless all: another's name may be nothing, or something else,
 * in a clean namespace.
 */
static Line*
rootlines(char *text, int all, int *np)
{
	char *line, *next, *f[6], *p;
	Line *v, *l;
	int n, i;

	if((text = strdup(text)) == nil || (v = mallocz((strlen(text)/4 + 1) * sizeof *v, 1)) == nil)
		sysfatal("no memory");
	l = v;
	for(line = text; *line != 0; line = next){
		if((next = strchr(line, '\n')) != nil)
			*next++ = 0;
		else
			next = line + strlen(line);
		n = tokenize(line, f, nelem(f));
		i = n > 1 && f[1][0] == '-' ? 2 : 1;
		if(n < i+2 || f[0][0] == '#' || strcmp(f[i+1], "/") != 0 || (!all && f[i][0] != '#'))
			continue;
		l->mount = strcmp(f[0], "mount") == 0;
		if(i == 2)
			for(p = f[1]+1; *p != 0; p++)
				if(*p == 'c')
					l->flag |= MCREATE;
		l->new = f[i];
		l->spec = n > i+2 ? f[i+2] : "";
		l++;
	}
	*np = l - v;
	return v;
}

/* the same at / of the clean namespace, in the order they were, which is all a union's -a and -b come to; then /bin */
static void
makeroot(Line *v, int n)
{
	Line *l;
	int fd, r, flag;

	for(l = v; l < v + n; l++){
		flag = l->flag | (l == v ? MREPL : MAFTER);
		if(l->mount){
			if((r = fd = open(l->new, ORDWR)) >= 0){
				r = mount(fd, -1, "/", flag, l->spec);
				close(fd);
			}
		}else
			r = bind(l->new, "/", flag);
		if(r < 0)	/* going on would show the boot image's files as the disk's */
			sysfatal("%s at /: %r", l->new);
	}
	if(n > 0 && (bind("/bin", "/bin", MREPL|MCREATE) < 0 || bind("#R/bin", "/bin", MAFTER) < 0))
		sysfatal("/bin: %r");
}

/* this process's namespace, through /proc, or #p if that isn't bound; nil if there's no way to it */
static char*
thisns(void)
{
	char name[64], *s;

	snprint(name, sizeof name, "/proc/%d/ns", getpid());
	if((s = readall(name)) != nil)
		return s;
	snprint(name, sizeof name, "#p/%d/ns", getpid());
	return readall(name);
}

void
main(int argc, char *argv[])
{
	char *file, *text, *ns, *path, *shell[] = {"rc", "-i", nil}, cwd[1024];
	Line *root;
	int aflag, lost, nroot, fd;

	argv0 = "newns";
	file = "/lib/namespace";
	aflag = 0;
	ARGBEGIN{
	case 'a':
		aflag = 1;
		break;
	case 'n':
		file = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	/* all that's read is read before: in the new namespace a name may be another file's */
	if((text = readall(file)) == nil)
		sysfatal("%s: %r", file);
	root = nil;
	nroot = lost = 0;
	if(!aflag){
		rootlines(text, 1, &nroot);
		if(nroot > 0)
			nroot = 0;	/* the file sees to it */
		else if((ns = thisns()) != nil)
			root = rootlines(ns, 0, &nroot);
		else
			lost = 1;
	}
	strcpy(cwd, "/");
	if((fd = open(".", OREAD)) >= 0){
		fd2path(fd, cwd, sizeof cwd);
		close(fd);
	}
	if(rfork(aflag ? RFNAMEG : RFCNAMEG) < 0)
		sysfatal("%r");		/* a sandbox's refusal, before what else it hasn't got */
	if(lost)
		sysfatal("no /proc to say what's at /");
	makeroot(root, nroot);
	nstext(file, text);	/* a line that fails has said so; the rest made what it could */
	if(chdir(cwd) < 0)
		chdir("/");

	if(argc == 0)
		argv = shell;
	path = argv[0];
	if(strchr(path, '/') == nil && path[0] != '#' && (path = smprint("/bin/%s", argv[0])) == nil)
		sysfatal("no memory");
	exec(path, argv);
	sysfatal("%s: %r", argv[0]);
}
