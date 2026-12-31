/*
 * makeos.c: cmd/make/os.c's place on the host, for tools/makecheck.py: the
 * host's files and environment, and nothing run. A recipe "run" (only -n's
 * $(MAKE) lines would be) succeeds, and $(shell) prints nothing.
 */
#include <sys/stat.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef _WIN32
#include <direct.h>
#define getcwd	_getcwd
#define chdir	_chdir
#endif

static int
hoststat(char *name, long long *mtime)
{
	struct stat s;

	if(stat(name, &s) < 0)
		return -1;
	*mtime = s.st_mtime;
	return 0;
}

static void*	hostopendir(char *name) { return opendir(name); }
static char*	hostreaddir(void *d) { struct dirent *e = readdir(d); return e != NULL ? e->d_name : NULL; }
static void	hostclosedir(void *d) { closedir(d); }
static char*	hostgetenv(char *name) { return getenv(name); }
static char*	hostgetcwd(char *b, int n) { return getcwd(b, n); }
static int	hostchdir(char *name) { return chdir(name); }

#include "prog.h"
#include "make.h"

static int	npid;

void
osinit(void)
{
}

int
osinterrupted(void)
{
	return 0;
}

int
osstat(char *name, File *f)
{
	long long t;

	memset(f, 0, sizeof *f);
	if(hoststat(name, &t) < 0)
		return -1;
	f->exists = 1;
	f->mtime = t;
	return 0;
}

int
osreaddir(char *name, List *l)
{
	void *d;
	char *s;

	if((d = hostopendir(name)) == nil)
		return -1;
	while((s = hostreaddir(d)) != nil)
		if(strcmp(s, ".") != 0 && strcmp(s, "..") != 0)
			listadd(l, estrdup(s));
	hostclosedir(d);
	return 0;
}

char*
osread(char *name, long *len)
{
	Buf b;
	char buf[8192];
	long n;
	int fd;

	if((fd = open(name, OREAD)) < 0)
		return nil;
	b = (Buf){nil, 0, 0};
	while((n = read(fd, buf, sizeof buf)) > 0)
		bufn(&b, buf, n);
	close(fd);
	if(len != nil)
		*len = b.n;
	return bufstr(&b);
}

int
osremove(char *name)
{
	USED(name);
	return -1;
}

int
oschdir(char *name)
{
	return hostchdir(name);
}

char*
osgetenv(char *name)
{
	char *s;

	return (s = hostgetenv(name)) != nil ? estrdup(s) : nil;
}

void
osputenv(char *name, char *val)
{
	USED(name);
	USED(val);
}

int
osrun(char *cmd)
{
	USED(cmd);
	return ++npid;
}

int
oswait(char **status)
{
	if(npid == 0)
		return -1;
	*status = estrdup("");
	return npid--;
}

char*
osshell(char *cmd)
{
	USED(cmd);
	return estrdup("");
}

int
oscpus(void)
{
	return 4;
}

char*
oscwd(void)
{
	char buf[1024];

	return estrdup(hostgetcwd(buf, sizeof buf) != nil ? buf : "/");
}

void
oswrite(int fd, char *s, long n)
{
	write(fd, s, n);
}
