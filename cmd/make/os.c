/*
 * os.c: what make asks of Torch: files, the environment, and rc for the
 * recipes. tests/host/makeos.c stands in for it on the host.
 */
#include <u.h>
#include <libc.h>
#include "make.h"

static int	interrupted;

static void
note(void *ureg, char *msg)
{
	USED(ureg);
	if(strcmp(msg, "interrupt") != 0)
		noted(NDFLT);
	interrupted = 1;		/* what's running had it too: wait for it, then clear up */
	noted(NCONT);
}

void
osinit(void)
{
	notify(note);
}

int
osinterrupted(void)
{
	return interrupted;
}

int
osstat(char *name, File *f)
{
	uchar buf[1024];
	char strs[1024];
	Dir d;
	int n;

	memset(f, 0, sizeof *f);
	if((n = stat(name, buf, sizeof buf)) < 0 || convM2D(buf, n, &d, strs) < 0)
		return -1;
	f->exists = 1;
	f->mtime = d.mtime;
	f->path = d.qid.path;
	f->vers = d.qid.vers;
	return 0;
}

int
osreaddir(char *name, List *l)
{
	Dir *d;
	long i, n;
	int fd;

	if((fd = open(name, OREAD)) < 0)
		return -1;
	while((n = dirread(fd, &d)) > 0){
		for(i = 0; i < n; i++)
			listadd(l, estrdup(d[i].name));
		free(d);
	}
	close(fd);
	return n < 0 ? -1 : 0;
}

/* what's left to read of fd */
static char*
readall(int fd, long *len)
{
	Buf b;
	char buf[8192];
	long n;

	b = (Buf){nil, 0, 0};
	while((n = read(fd, buf, sizeof buf)) > 0)
		bufn(&b, buf, n);
	if(len != nil)
		*len = b.n;
	if(n < 0){
		free(b.s);
		return nil;
	}
	return bufstr(&b);
}

char*
osread(char *name, long *n)
{
	char *s;
	int fd;

	if((fd = open(name, OREAD)) < 0)
		return nil;
	s = readall(fd, n);
	close(fd);
	return s;
}

/* a list of rc's has a 0 between its elements: here it's words */
char*
osgetenv(char *name)
{
	char path[128], *s;
	long n, i;

	if(strchr(name, '/') != nil || *name == 0 || strlen(name) > sizeof path - 6)
		return nil;
	snprint(path, sizeof path, "/env/%s", name);
	if((s = osread(path, &n)) == nil)
		return nil;
	while(n > 0 && s[n-1] == 0)
		n--;
	for(i = 0; i < n; i++)
		if(s[i] == 0)
			s[i] = ' ';
	return s;
}

void
osputenv(char *name, char *val)
{
	if(putenv(name, val) < 0)
		fprint(2, "make: can't put %s in the environment: %r\n", name);
}

static void
runrc(char *cmd)
{
	char *argv[4];

	argv[0] = "rc";
	argv[1] = "-c";
	argv[2] = cmd;
	argv[3] = nil;
	exec("/bin/rc", argv);
	fprint(2, "make: can't run rc: %r\n");
	exits("exec");
}

int
osrun(char *cmd)
{
	int pid;

	if((pid = fork()) == 0)
		runrc(cmd);
	return pid;
}

/* a recipe that ended while $(shell) waited for its own command: oswait's to give, later */
typedef struct Ended Ended;
struct Ended {
	Ended	*next;
	int	pid;
	char	*status;
};
static Ended	*ended;

int
oswait(char **status)
{
	Ended *e;
	Waitmsg *w;
	int again, pid;

	if((e = ended) != nil){
		ended = e->next;
		pid = e->pid;
		*status = e->status;
		free(e);
		return pid;
	}

	for(again = 0; (w = wait()) == nil; again++)
		if(!interrupted || again > 0)
			return -1;		/* no children; or a note, once: they'll end of it */
	pid = w->pid;
	*status = estrdup(w->msg);
	free(w);
	return pid;
}

char*
osshell(char *cmd)
{
	Ended *e, *others;
	char *s, *status;
	int fd[2], pid, p;

	if(pipe(fd) < 0)
		fatalat(here, "$(shell): %r");
	if((pid = fork()) < 0)
		fatalat(here, "$(shell): %r");
	if(pid == 0){
		close(fd[0]);
		dup(fd[1], 1);
		close(fd[1]);
		runrc(cmd);
	}
	close(fd[1]);
	s = readall(fd[0], nil);
	close(fd[0]);
	others = nil;
	while((p = oswait(&status)) >= 0){
		if(p == pid){
			free(status);
			break;
		}
		e = emalloc(sizeof *e);
		e->next = others;
		e->pid = p;
		e->status = status;
		others = e;
	}
	while((e = others) != nil){
		others = e->next;
		e->next = ended;
		ended = e;
	}
	return s != nil ? s : estrdup("");
}

int
osremove(char *name)
{
	return remove(name);
}

int
oschdir(char *name)
{
	return chdir(name);
}

/* a line of /dev/sysstat for each CPU */
int
oscpus(void)
{
	char *s, *p;
	int n;

	if((s = osread("/dev/sysstat", nil)) == nil)
		return 1;
	n = 0;
	for(p = s; p != nil && *p != 0; p = strchr(p, '\n')){
		if(*p == '\n')
			p++;
		if(strncmp(p, "cpu", 3) == 0)
			n++;
		if(*p == 0)
			break;
	}
	free(s);
	return n > 0 ? n : 1;
}

char*
oscwd(void)
{
	char buf[1024];
	int fd;

	buf[0] = 0;
	if((fd = open(".", OREAD)) >= 0){
		if(fd2path(fd, buf, sizeof buf) < 0)
			buf[0] = 0;
		close(fd);
	}
	return estrdup(buf[0] != 0 ? buf : "/");
}

void
oswrite(int fd, char *s, long n)
{
	write(fd, s, n);
}
