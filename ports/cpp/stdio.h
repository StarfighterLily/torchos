/*
 * stdio.h for Plan 9's cpp (third_party/cpp), built on Torch's libc as
 * it was on Plan 9's: the little of Plan 9's stdio it uses, which is
 * messages on stderr. The functions are ports/cpp/plan9.c's.
 */
typedef struct FILE FILE;

enum {
	BUFSIZ = 8192,
};

#define NULL	((void*)0)
#define EOF	(-1)

extern FILE	*stderr;

int	fprintf(FILE*, const char*, ...);
int	fputc(int, FILE*);
int	fflush(FILE*);
void	setbuf(FILE*, char*);
int	snprintf(char*, usize, const char*, ...);
