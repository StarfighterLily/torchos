/*
 * spawn.c: posix_spawn and its file actions, by fork and exec. The
 * actions are a list the child walks before it execs; an action or exec
 * that fails there ends the child with status 127, as POSIX allows when
 * the failure is found after posix_spawn has returned. A program that
 * isn't there, or can't be run, is found before the fork, so that the
 * caller is told so, as glibc's and musl's posix_spawn tell it. Errors
 * are returned, not put in errno.
 */
#include <spawn.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

enum {
	Adup2,
	Aclose,
	Aopen,
};

struct _spawnact {
	_spawnact	*next;
	int	op;
	int	fd;
	int	newfd;	/* dup2's */
	char	*path;	/* open's */
	int	flags;
	mode_t	mode;
};

int
posix_spawn_file_actions_init(posix_spawn_file_actions_t *fa)
{
	fa->first = fa->last = NULL;
	return 0;
}

int
posix_spawn_file_actions_destroy(posix_spawn_file_actions_t *fa)
{
	_spawnact *a, *next;

	for(a = fa->first; a != NULL; a = next){
		next = a->next;
		free(a->path);
		free(a);
	}
	fa->first = fa->last = NULL;
	return 0;
}

static _spawnact*
add(posix_spawn_file_actions_t *fa, int op, int fd)
{
	_spawnact *a;

	if(fd < 0)
		return NULL;
	a = calloc(1, sizeof *a);
	if(a == NULL)
		return NULL;
	a->op = op;
	a->fd = fd;
	if(fa->last != NULL)
		fa->last->next = a;
	else
		fa->first = a;
	fa->last = a;
	return a;
}

int
posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *fa, int fd, int newfd)
{
	_spawnact *a;

	if(newfd < 0)
		return EBADF;
	if((a = add(fa, Adup2, fd)) == NULL)
		return fd < 0 ? EBADF : ENOMEM;
	a->newfd = newfd;
	return 0;
}

int
posix_spawn_file_actions_addclose(posix_spawn_file_actions_t *fa, int fd)
{
	if(add(fa, Aclose, fd) == NULL)
		return fd < 0 ? EBADF : ENOMEM;
	return 0;
}

int
posix_spawn_file_actions_addopen(posix_spawn_file_actions_t *fa, int fd, const char *path, int flags, mode_t mode)
{
	_spawnact *a;
	char *p;

	if(fd < 0)
		return EBADF;
	if((p = strdup(path)) == NULL)
		return ENOMEM;
	if((a = add(fa, Aopen, fd)) == NULL){
		free(p);
		return ENOMEM;
	}
	a->path = p;
	a->flags = flags;
	a->mode = mode;
	return 0;
}

int
posix_spawnattr_init(posix_spawnattr_t *at)
{
	at->flags = 0;
	return 0;
}

int
posix_spawnattr_destroy(posix_spawnattr_t *at)
{
	(void)at;
	return 0;
}

/* in the child: the actions, then the exec; it returns only if one failed */
static void
child(const char *path, const posix_spawn_file_actions_t *fa, char *const argv[], int search)
{
	_spawnact *a;
	int fd;

	for(a = fa != NULL ? fa->first : NULL; a != NULL; a = a->next){
		switch(a->op){
		case Adup2:
			/* dup2 of a descriptor to itself clears its close-on-exec, as POSIX has it */
			if(a->fd == a->newfd)
				fcntl(a->fd, F_SETFD, 0);
			else if(dup2(a->fd, a->newfd) < 0)
				return;
			break;
		case Aclose:
			close(a->fd);
			break;
		case Aopen:
			if((fd = open(a->path, a->flags, a->mode)) < 0)
				return;
			if(fd != a->fd){
				if(dup2(fd, a->fd) < 0)
					return;
				close(fd);
			}
			break;
		}
	}
	if(search)
		execvp(path, argv);
	else
		execv(path, argv);
}

static int
spawn(pid_t *pidp, const char *path, const posix_spawn_file_actions_t *fa, char *const argv[], int search)
{
	pid_t pid;
	char buf[1024];

	/* where execvp looks: a name with no slash is /bin's */
	if(search && strchr(path, '/') == NULL){
		snprintf(buf, sizeof buf, "/bin/%s", path);
		if(access(buf, X_OK) < 0)
			return errno;
	}else if(access(path, X_OK) < 0)
		return errno;
	pid = fork();
	if(pid < 0)
		return errno;
	if(pid == 0){
		child(path, fa, argv, search);
		_exit(127);
	}
	if(pidp != NULL)
		*pidp = pid;
	return 0;
}

/* the environment is /env, which the child shares: envp is ignored, as execve's is */
int
posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *at,
	char *const argv[], char *const envp[])
{
	(void)at;
	(void)envp;
	return spawn(pid, path, fa, argv, 0);
}

int
posix_spawnp(pid_t *pid, const char *file, const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *at,
	char *const argv[], char *const envp[])
{
	(void)at;
	(void)envp;
	return spawn(pid, file, fa, argv, 1);
}
