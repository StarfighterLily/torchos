#include <u.h>
#include <libc.h>

/*
 * sandbox: run a program confined (docs/files.md, "Confining a program").
 *
 *	sandbox [-nonet] [-ro dir]... [-bind new old]... cmd [arg...]
 *
 * In a copy of the namespace and of the environment: the devices a
 * confined program has no business with are masked and their binds
 * undone, what's at /proc and /srv (and /net) is unmounted; then each
 * -ro dir gets an rofs over it, with the devices bound below it bound
 * again; then the -binds, each new named as it was before any of that;
 * then devmask and nomount, and cmd is exec'd in place.
 *
 * The namespace is read from /proc/n/ns, the lines ns prints, which is
 * how sandbox knows what was bound where.
 */

enum {
	Maxopt	= 16,	/* of -ro, and of -bind */
};

typedef struct Line Line;
struct Line {
	int	mount;		/* a mount line, else a bind */
	int	flag;
	char	*new;
	char	*old;
	int	gone;		/* taken out of the sandbox */
};

typedef struct Bind Bind;
struct Bind {
	char	*new;
	char	*old;
	char	*full;	/* new's name from / */
};

static char *rodir[Maxopt];
static int nro;
static Bind binds[Maxopt];
static int nbind;
static int nonet;

static Line *line;
static int nline;

/* what a sandbox has no use for (docs/files.md); -nonet adds the network */
static char basemask[] = "PSgkmstuv";
static char netmask[] = "Il";
static char *gonedirs[] = {"/proc", "/srv", "/net"};

static void
usage(void)
{
	fprint(2, "usage: sandbox [-nonet] [-ro dir]... [-bind new old]... cmd [arg...]\n");
	exits("usage");
}

/* path strictly below dir */
static int
below(char *path, char *dir)
{
	usize n;

	if(strcmp(dir, "/") == 0)
		return path[0] == '/' && path[1] != 0;
	n = strlen(dir);
	return strncmp(path, dir, n) == 0 && path[n] == '/';
}

/* the whole of a file, with a 0 after it */
static char*
readall(char *name)
{
	char *buf, *nb;
	long n, len, cap;
	int fd;

	if((fd = open(name, OREAD)) < 0)
		return nil;
	len = 0;
	cap = 4096;
	buf = malloc(cap);
	while(buf != nil){
		if(len + 1 >= cap){
			if((nb = realloc(buf, cap *= 2)) == nil)
				break;
			buf = nb;
		}
		if((n = read(fd, buf + len, cap - len - 1)) <= 0){
			if(n < 0)
				break;
			close(fd);
			buf[len] = 0;
			return buf;
		}
		len += n;
	}
	free(buf);
	close(fd);
	return nil;
}

/* ns's lines: bind [-abc] new old, mount [-abc] post old [spec] */
static void
parsens(char *text)
{
	char *l, *f[6], *nl;
	Line *p;
	int n, i;

	n = 1;
	for(char *s = text; *s != 0; s++)
		n += *s == '\n';
	line = mallocz(n * sizeof *line, 1);
	if(line == nil)
		sysfatal("out of memory");
	for(l = text; l != nil && *l != 0; l = nl){
		if((nl = strchr(l, '\n')) != nil)
			*nl++ = 0;
		n = tokenize(l, f, nelem(f));
		if(n < 3)
			continue;
		p = &line[nline];
		p->mount = strcmp(f[0], "mount") == 0;
		p->flag = 0;
		i = 1;
		if(f[1][0] == '-'){
			for(char *s = f[1]+1; *s != 0; s++)
				p->flag |= *s == 'b' ? MBEFORE : *s == 'a' ? MAFTER : *s == 'c' ? MCREATE : 0;
			i = 2;
		}
		if(n < i + 2)
			continue;
		p->new = f[i];
		p->old = f[i+1];
		nline++;
	}
}

/*
 * The terminal it was run at, when that's a serial line (login(8)): kept,
 * since without these /dev/cons would be the machine's console.
 */
static int
ourterm(Line *l)
{
	return strncmp(l->new, "#t/", 3) == 0 && (strcmp(l->old, "/dev/cons") == 0 || strcmp(l->old, "/dev/consctl") == 0);
}

/*
 * Out of the copy: binds of the masked devices, and whatever is at
 * /proc, /srv and (with -nonet) /net, with everything below them.
 */
static void
takeout(char *mask)
{
	Line *l;
	char *d;
	int mounted;

	for(l = line; l < line + nline; l++){
		if(l->mount || l->new[0] != '#' || l->new[1] == 0 || strchr(mask, l->new[1]) == nil || ourterm(l))
			continue;
		if(unmount(l->new, l->old) < 0)
			sysfatal("unmount %s %s: %r", l->new, l->old);
		l->gone = 1;
	}
	for(int i = 0; i < (int)nelem(gonedirs); i++){
		d = gonedirs[i];
		if(strcmp(d, "/net") == 0 && !nonet)
			continue;
		mounted = 0;
		for(l = line; l < line + nline; l++){
			if(strcmp(l->old, d) == 0 || below(l->old, d)){
				mounted |= strcmp(l->old, d) == 0 && !l->gone;
				l->gone = 1;
			}
		}
		if(mounted && unmount(nil, d) < 0)
			sysfatal("unmount %s: %r", d);
	}
}

static int
devbind(Line *l)
{
	return !l->mount && l->new[0] == '#';
}

static int
deeper(const void *a, const void *b)
{
	return strlen((*(Line**)b)->old) - strlen((*(Line**)a)->old);
}

/* a -bind's new is this mount point, held by hold as a union */
static int
heldmount(char *old)
{
	for(int i = 0; i < nbind; i++)
		if(strcmp(binds[i].full, old) == 0)
			return 1;
	return 0;
}

/*
 * What's mounted below dir, out of this namespace: the view covers it
 * and the devices are bound again, and the entries left would cover
 * files no name reaches. The deepest first, while what's above them
 * can still be walked through. Not a mount point a -bind's new is:
 * its union, emptied, would bind only its first member.
 */
static char*
unmountbelow(char *dir)
{
	Line **v, *l;
	int n, i, k;

	if((v = malloc(nline * sizeof *v)) == nil)
		return smprint("out of memory");
	n = 0;
	for(l = line; l < line + nline; l++){
		if(l->gone || !below(l->old, dir) || heldmount(l->old))
			continue;
		/* once for each mount point */
		for(k = 0; k < n; k++)
			if(strcmp(v[k]->old, l->old) == 0)
				break;
		if(k == n)
			v[n++] = l;
	}
	qsort(v, n, sizeof *v, deeper);
	for(i = 0; i < n; i++)
		if(unmount(nil, v[i]->old) < 0){
			free(v);
			return smprint("unmount %s: %r", v[i]->old);
		}
	free(v);
	for(l = line; l < line + nline; l++)
		if(!l->gone && below(l->old, dir) && !devbind(l))
			l->gone = 1;
	return nil;
}

/*
 * dir's view: rofs, serving the namespace as it is now (its copy is
 * taken as it starts, before anything is unmounted), mounted over dir;
 * then the devices below dir bound on it again, in ns's order.
 */
static char*
mountview(char *dir)
{
	char *e, *args[] = {"rofs", "-i", dir, nil};
	Line *l;
	int p[2];

	if(pipe(p) < 0)
		return smprint("pipe: %r");
	switch(rfork(RFPROC|RFNAMEG|RFFDG|RFNOWAIT|RFNOTEG)){
	case -1:
		return smprint("rfork: %r");
	case 0:
		dup(p[1], 0);
		close(p[0]);
		close(p[1]);
		exec("/bin/rofs", args);
		sysfatal("exec /bin/rofs: %r");
	}
	close(p[1]);
	if((e = unmountbelow(dir)) != nil){
		close(p[0]);
		return e;
	}
	if(mount(p[0], -1, dir, MREPL|MCREATE, "") < 0){
		close(p[0]);
		return smprint("mount %s: %r", dir);
	}
	close(p[0]);
	for(l = line; l < line + nline; l++){
		if(l->gone || !devbind(l) || !below(l->old, dir))
			continue;
		if(bind(l->new, l->old, l->flag) < 0)
			return smprint("bind %s %s: %r", l->new, l->old);
	}
	return nil;
}

/*
 * binds[i].new, binds[i-1].new ... binds[0].new held as the current
 * directories of a chain of processes sharing the namespace, the last of
 * which mounts the views; then, as the chain unwinds, each binds its own
 * at old, in the order given. A name can't be kept any other way, and a
 * new under a -ro dir must be what it was, not the view.
 */
static char*
hold(int i)
{
	Waitmsg *w;
	char *e;

	if(i < 0){
		for(int k = 0; k < nro; k++)
			if((e = mountview(rodir[k])) != nil)
				return e;
		return nil;
	}
	if(chdir(binds[i].new) < 0)
		return smprint("%s: %r", binds[i].new);
	switch(rfork(RFPROC|RFFDG)){
	case -1:
		return smprint("rfork: %r");
	case 0:
		exits(hold(i - 1));
	}
	if((w = wait()) == nil)
		return smprint("wait: %r");
	e = w->msg[0] != 0 ? strdup(w->msg) : nil;
	free(w);
	if(e != nil)
		return e;
	if(bind(".", binds[i].old, MREPL|MCREATE) < 0)
		return smprint("bind %s %s: %r", binds[i].new, binds[i].old);
	return nil;
}

/* a name by which dir can be found again from /, whatever . is then */
static char*
fullname(char *dir)
{
	char buf[1024];
	int fd;

	if((fd = open(dir, OREAD)) < 0)
		sysfatal("%s: %r", dir);
	if(fd2path(fd, buf, sizeof buf) < 0)
		sysfatal("%s: %r", dir);
	close(fd);
	return strdup(buf);
}

/* ctl or ns of this process: through /proc, or #p if /proc isn't bound */
static char*
procfile(char *file)
{
	char *name;
	Dir d;

	name = smprint("/proc/%d/%s", getpid(), file);
	if(name != nil && dirstat(name, &d) == 0)
		return name;
	free(name);
	return smprint("#p/%d/%s", getpid(), file);
}

void
main(int argc, char **argv)
{
	char *ns, *cwd, *e, *prog, mask[16];
	int ctl;

	argv0 = "sandbox";
	for(argv++, argc--; argc > 0 && argv[0][0] == '-'; argv++, argc--){
		if(strcmp(argv[0], "-nonet") == 0)
			nonet = 1;
		else if(strcmp(argv[0], "-ro") == 0 && argc > 1 && nro < Maxopt){
			rodir[nro] = fullname(argv[1]);
			/* below() compares it with ns's mount points, and rofs serves it by name */
			if(rodir[nro++][0] != '/')
				sysfatal("-ro %s: not a name from /: %s", argv[1], rodir[nro-1]);
			argv++, argc--;
		}else if(strcmp(argv[0], "-bind") == 0 && argc > 2 && nbind < Maxopt){
			binds[nbind].new = argv[1];
			binds[nbind].full = fullname(argv[1]);
			binds[nbind++].old = argv[2];
			argv += 2, argc -= 2;
		}else
			usage();
	}
	if(argc == 0)
		usage();
	cwd = fullname(".");

	if(rfork(RFNAMEG|RFENVG) < 0)
		sysfatal("rfork: %r");
	if((ctl = open(procfile("ctl"), OWRITE|OCEXEC)) < 0)
		sysfatal("ctl: %r");
	if((ns = readall(procfile("ns"))) == nil)
		sysfatal("ns: %r");
	parsens(ns);
	snprint(mask, sizeof mask, "%s%s", basemask, nonet ? netmask : "");

	takeout(mask);
	if((e = hold(nbind - 1)) != nil)
		sysfatal("%s", e);
	if(fprint(ctl, "devmask -%s\nnomount\n", mask) < 0)
		sysfatal("ctl: %r");
	close(ctl);
	if(chdir(cwd) < 0)
		chdir("/");

	prog = argv[0];
	if(strchr(prog, '/') == nil)
		prog = smprint("/bin/%s", argv[0]);
	exec(prog, argv);
	sysfatal("%s: %r", argv[0]);
}
