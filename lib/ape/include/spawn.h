/*
 * spawn.h: posix_spawn, as fork and exec (lib/ape/spawn.c). The file
 * actions are done in the child in the order they were added; of the
 * attributes, none is kept (a nil one is what's expected). An exec that
 * fails in the child makes it exit with status 127, which waitpid sees.
 */
#ifndef _APE_SPAWN_H
#define _APE_SPAWN_H

#include <sys/types.h>

typedef struct _spawnact	_spawnact;

typedef struct {
	_spawnact	*first;
	_spawnact	*last;
} posix_spawn_file_actions_t;

typedef struct {
	int	flags;
} posix_spawnattr_t;

int	posix_spawn(pid_t*, const char*, const posix_spawn_file_actions_t*, const posix_spawnattr_t*,
		char *const[], char *const[]);
int	posix_spawnp(pid_t*, const char*, const posix_spawn_file_actions_t*, const posix_spawnattr_t*,
		char *const[], char *const[]);
int	posix_spawn_file_actions_init(posix_spawn_file_actions_t*);
int	posix_spawn_file_actions_destroy(posix_spawn_file_actions_t*);
int	posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t*, int, int);
int	posix_spawn_file_actions_addclose(posix_spawn_file_actions_t*, int);
int	posix_spawn_file_actions_addopen(posix_spawn_file_actions_t*, int, const char*, int, mode_t);
int	posix_spawnattr_init(posix_spawnattr_t*);
int	posix_spawnattr_destroy(posix_spawnattr_t*);

#endif
