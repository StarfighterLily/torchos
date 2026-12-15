/*
 * main.c: how an ape program starts and ends, and its environment.
 *
 * An ape program is linked with --wrap=main (Makefile), so libc's _start
 * calls __wrap_main here, which makes environ from /env and calls the
 * program's own main (__real_main); main returning is exit(), which runs
 * the atexit functions and flushes every stream before exits. libc and the
 * port are both left as they are.
 *
 * The environment is /env, a file per variable. getenv reads it each time
 * (a child may have changed it), keeping one copy of each name's value so
 * that asking again doesn't leak; setenv writes it. rc keeps a list's
 * elements apart with 0 bytes: here they are joined with spaces.
 */
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/wait.h>
#include "sys9.h"

int	__real_main(int, char**, char**);

char	**environ;
static char	*noenv[1];

enum {
	Natexit	= 32,
};
static void	(*atexits[Natexit])(void);
static int	natexit;

typedef struct Env Env;
struct Env {
	char	*name;
	char	*val;
	Env	*next;
};
static Env	*envs;

/* name=value for each file of /env */
static void
mkenviron(void)
{
	_Dir *d;
	long n, i, k;
	int fd;
	char *v, *s;

	environ = noenv;
	if((fd = _OPEN("/env", _OREAD)) < 0)
		return;
	n = _DIRREAD(fd, &d);
	close(fd);
	if(n <= 0)
		return;
	if((environ = malloc((n + 1) * sizeof(char*))) == NULL){
		environ = noenv;
		free(d);
		return;
	}
	k = 0;
	for(i = 0; i < n; i++){
		if(d[i].mode & _DMDIR)
			continue;
		if((v = getenv(d[i].name)) == NULL)
			continue;
		if((s = malloc(strlen(d[i].name) + 1 + strlen(v) + 1)) == NULL)
			break;
		strcpy(s, d[i].name);
		strcat(s, "=");
		strcat(s, v);
		environ[k++] = s;
	}
	environ[k] = NULL;
	free(d);
}

int
__wrap_main(int argc, char **argv)
{
	mkenviron();
	exit(__real_main(argc, argv, environ));
}

int
atexit(void (*f)(void))
{
	if(natexit == Natexit)
		return -1;
	atexits[natexit++] = f;
	return 0;
}

/* a status of 0 is success (exits(nil)); any other is its number as the exit string */
void
_exit(int status)
{
	char buf[16];

	if(status == 0)
		_EXITS(NULL);
	snprintf(buf, sizeof buf, "%d", status);
	_EXITS(buf);
}

void
_Exit(int status)
{
	_exit(status);
}

void
exit(int status)
{
	while(natexit > 0)
		atexits[--natexit]();
	_stdioexit();
	_exit(status);
}

void
_apeassert(const char *e, const char *file, int line)
{
	fprintf(stderr, "assertion failed: %s, %s:%d\n", e, file, line);
	abort();
}

/* the file's bytes, malloc'd, with a list's 0s between elements made spaces and a last one dropped */
static char*
readenv(const char *name)
{
	char path[300], *v, *nv;
	size_t have, i;
	ssize_t n;
	int fd;

	if(strchr(name, '/') != NULL || strlen(name) > 255)
		return NULL;
	snprintf(path, sizeof path, "/env/%s", name);
	if((fd = _OPEN(path, _OREAD)) < 0)
		return NULL;
	v = NULL;
	have = 0;
	for(;;){
		if((nv = realloc(v, have + 256 + 1)) == NULL){
			free(v);
			close(fd);
			return NULL;
		}
		v = nv;
		if((n = read(fd, v + have, 256)) <= 0)
			break;
		have += n;
	}
	close(fd);
	if(have > 0 && v[have-1] == 0)
		have--;
	for(i = 0; i < have; i++)
		if(v[i] == 0)
			v[i] = ' ';
	v[have] = 0;
	return v;
}

char*
getenv(const char *name)
{
	Env *e;
	char *v;

	if((v = readenv(name)) == NULL)
		return NULL;
	for(e = envs; e != NULL; e = e->next)
		if(strcmp(e->name, name) == 0)
			break;
	if(e == NULL){
		if((e = malloc(sizeof *e)) == NULL || (e->name = strdup(name)) == NULL){
			free(e);
			free(v);
			return NULL;
		}
		e->val = NULL;
		e->next = envs;
		envs = e;
	}
	free(e->val);
	e->val = v;
	return v;
}

int
setenv(const char *name, const char *val, int overwrite)
{
	char *old;

	if(name == NULL || *name == 0 || strchr(name, '=') != NULL)
		return _seterr(EINVAL);
	if(!overwrite && (old = readenv(name)) != NULL){
		free(old);
		return 0;
	}
	if(_PUTENV(name, val) < 0)
		return _syserr();
	return 0;
}

int
unsetenv(const char *name)
{
	char path[300];

	if(name == NULL || *name == 0 || strchr(name, '=') != NULL || strchr(name, '/') != NULL || strlen(name) > 255)
		return _seterr(EINVAL);
	snprintf(path, sizeof path, "/env/%s", name);
	remove(path);
	return 0;
}

/* name=value: the string itself isn't kept, as /env holds the value */
int
putenv(char *s)
{
	char *eq, *name;
	int r;

	if((eq = strchr(s, '=')) == NULL)
		return unsetenv(s);
	if((name = strndup(s, eq - s)) == NULL)
		return _seterr(ENOMEM);
	r = setenv(name, eq + 1, 1);
	free(name);
	return r;
}

/* rc -c the command; its exit as a wait status */
int
system(const char *cmd)
{
	pid_t pid;
	int status;

	if(cmd == NULL)
		return access("/bin/rc", X_OK) == 0;
	fflush(NULL);
	switch(pid = fork()){
	case -1:
		return -1;
	case 0:
		execl("/bin/rc", "rc", "-c", cmd, (char*)NULL);
		_exit(127);
	}
	if(waitpid(pid, &status, 0) < 0)
		return -1;
	return status;
}
