/*
 * font.h: in front of libgfx's font.c and its test on the host (tests/host/fonttest.c), what they use of Torch's libc
 * that tools/hostlib/libc.h hasn't: files are the test's own, so that it can damage them.
 */
#include <u.h>
#include <libc.h>

enum {
	OREAD	= 0,
};

int	t_open(char*, int);
long	t_read(int, void*, long);
int	t_close(int);
int	getfields(char*, char**, int, int, const char*);
int	tokenize(char*, char**, int);
char*	smprint(const char*, ...) __attribute__((format(printf, 1, 2)));

#define open t_open
#define read t_read
#define close t_close
