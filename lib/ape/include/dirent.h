/* dirent.h: a directory read with dirread, an entry at a time */
#ifndef _APE_DIRENT_H
#define _APE_DIRENT_H

#include <sys/types.h>

struct dirent {
	ino_t	d_ino;
	char	d_name[256];
};

typedef struct _DIR DIR;

DIR*	opendir(const char*);
DIR*	fdopendir(int);
struct dirent*	readdir(DIR*);
void	rewinddir(DIR*);
int	closedir(DIR*);
int	dirfd(DIR*);

#endif
