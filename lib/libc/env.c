#include <u.h>
#include <libc.h>

/*
 * The environment is the files of /env, one per variable (#e,
 * docs/files.md). A value is the file's bytes; rc keeps a list's
 * elements apart with 0 bytes between them.
 */

char*
getenv(const char *name)
{
	char path[128], *v, *nv;
	long n, have;
	int fd;

	if(strchr(name, '/') != nil || strlen(name) > sizeof path - 6){
		werrstr("bad environment name");
		return nil;
	}
	snprint(path, sizeof path, "/env/%s", name);
	if((fd = open(path, OREAD)) < 0)
		return nil;
	have = 0;
	v = nil;
	for(;;){
		if((nv = realloc(v, have + 256 + 1)) == nil){
			free(v);
			close(fd);
			return nil;
		}
		v = nv;
		n = read(fd, v + have, 256);
		if(n <= 0)
			break;
		have += n;
	}
	close(fd);
	v[have] = 0;
	return v;
}

int
putenv(const char *name, const char *val)
{
	char path[128];
	long n;
	int fd;

	if(strchr(name, '/') != nil || strlen(name) > sizeof path - 6){
		werrstr("bad environment name");
		return -1;
	}
	snprint(path, sizeof path, "/env/%s", name);
	if((fd = create(path, OWRITE, 0664)) < 0)
		return -1;
	n = strlen(val);
	if(write(fd, (void*)val, n) != n){
		close(fd);
		return -1;
	}
	close(fd);
	return 0;
}
