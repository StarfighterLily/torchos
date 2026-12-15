/*
 * stdio.h: C's buffered streams, over Torch's file descriptors. printf's
 * %e %f %g %a, and scanf's %e %f %g (by strtod), are David Gay's dtoa.c
 * (design.md, D17).
 * Each FILE is one process's: there are no locks, so flockfile and the
 * _unlocked forms are the plain ones.
 */
#ifndef _APE_STDIO_H
#define _APE_STDIO_H

#include <stddef.h>
#include <stdarg.h>
#include <sys/types.h>

#define BUFSIZ		8192
#define EOF		(-1)
#define FOPEN_MAX	64
#define FILENAME_MAX	1024
#define L_tmpnam	32
#define TMP_MAX		10000
#define P_tmpdir	"/tmp"

#define SEEK_SET	0
#define SEEK_CUR	1
#define SEEK_END	2

#define _IOFBF		0
#define _IOLBF		1
#define _IONBF		2

typedef long long	fpos_t;

typedef struct _FILE FILE;
struct _FILE {
	int	fd;
	int	flags;		/* _Fread, _Fwrite... (stdio.c) */
	int	mode;		/* _IOFBF, _IOLBF, _IONBF */
	unsigned char	*buf;	/* nil until the first use */
	size_t	size;
	unsigned char	*rp;	/* reading: the next byte, and the end of what's there */
	unsigned char	*re;
	unsigned char	*wp;	/* writing: the next free byte */
	int	unget;		/* a byte pushed back, or EOF */
	int	pid;		/* popen's child */
	FILE	*next;		/* every open FILE, for fflush(NULL) and exit */
};

extern FILE	*stdin;
extern FILE	*stdout;
extern FILE	*stderr;

FILE*	fopen(const char*, const char*);
FILE*	freopen(const char*, const char*, FILE*);
FILE*	fdopen(int, const char*);
int	fclose(FILE*);
int	fflush(FILE*);
int	setvbuf(FILE*, char*, int, size_t);
void	setbuf(FILE*, char*);
int	fileno(FILE*);

size_t	fread(void*, size_t, size_t, FILE*);
size_t	fwrite(const void*, size_t, size_t, FILE*);
int	scanf(const char*, ...);
int	fscanf(FILE*, const char*, ...);
int	sscanf(const char*, const char*, ...);
int	vscanf(const char*, va_list);
int	vfscanf(FILE*, const char*, va_list);
int	vsscanf(const char*, const char*, va_list);

int	fgetc(FILE*);
int	getc(FILE*);
int	getchar(void);
int	ungetc(int, FILE*);
char*	fgets(char*, int, FILE*);
int	fputc(int, FILE*);
int	putc(int, FILE*);
int	putchar(int);
int	fputs(const char*, FILE*);
int	puts(const char*);
ssize_t	getline(char**, size_t*, FILE*);
ssize_t	getdelim(char**, size_t*, int, FILE*);

int	fseek(FILE*, long, int);
int	fseeko(FILE*, off_t, int);
long	ftell(FILE*);
off_t	ftello(FILE*);
void	rewind(FILE*);
int	fgetpos(FILE*, fpos_t*);
int	fsetpos(FILE*, const fpos_t*);
int	feof(FILE*);
int	ferror(FILE*);
void	clearerr(FILE*);

int	printf(const char*, ...) __attribute__((format(printf, 1, 2)));
int	fprintf(FILE*, const char*, ...) __attribute__((format(printf, 2, 3)));
int	sprintf(char*, const char*, ...) __attribute__((format(printf, 2, 3)));
int	snprintf(char*, size_t, const char*, ...) __attribute__((format(printf, 3, 4)));
int	dprintf(int, const char*, ...) __attribute__((format(printf, 2, 3)));
int	vprintf(const char*, va_list);
int	vfprintf(FILE*, const char*, va_list);
int	vsprintf(char*, const char*, va_list);
int	vsnprintf(char*, size_t, const char*, va_list);
int	vdprintf(int, const char*, va_list);

void	perror(const char*);
int	remove(const char*) __asm__("_ape_remove");
int	rename(const char*, const char*);
FILE*	tmpfile(void);
char*	tmpnam(char*);

/* rc -c the command, its output or input through a pipe */
FILE*	popen(const char*, const char*);
int	pclose(FILE*);

void	flockfile(FILE*);
void	funlockfile(FILE*);
int	ftrylockfile(FILE*);
#define getc_unlocked(f)	getc(f)
#define putc_unlocked(c, f)	putc(c, f)
#define getchar_unlocked()	getchar()
#define putchar_unlocked(c)	putchar(c)

#endif
