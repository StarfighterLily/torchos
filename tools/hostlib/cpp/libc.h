/*
 * libc.h for Plan 9's cpp (third_party/cpp) built for the host, the
 * Makefile's $(HB)/cpp, which the host's build with cproc (tools/ccbuild.py)
 * runs as Torch runs its own: what cpp wants of Plan 9's libc that the
 * host's C library hasn't, or has under another meaning, as ports/cpp's
 * libc.h is for Torch. The functions are cpp.c's, beside this; strings,
 * malloc, getenv, strtok, atol and stdio's messages are the host's own,
 * and chartorune is Torch's (lib/libc/utf.c). Files are read and written
 * as bytes: the host's text mode would change line ends.
 */
#pragma once

#include <u.h>

/*
 * cpp's #if arithmetic is long's, which Torch's 64 bits make it, where a
 * Windows host's long has 32: so once the host's headers are all in
 * (stdio.h too, which cpp includes after this), long is long long, in
 * cpp's code and in this file's functions alike. cpp itself never says
 * long long.
 */
#include <stdio.h>
#define long	long long

#define open		p9open
#define create		p9create
#define read		p9read
#define write		p9write
#define close		p9close
#define dup		p9dup
#define exits		p9exits
#define sysfatal	p9sysfatal
#define time		p9time
#define ctime		p9ctime
#define getwd		p9getwd
#define dirfstat	p9dirfstat

typedef unsigned long	ulong;

/* Torch's u.h has no NULL, and cpp.h makes it 0 where nothing has (as in Token's initialisers) */
#undef NULL

enum {
	UTFmax	= 4,
	Runeself = 0x80,
	Runeerror = 0xFFFD,
	Runemax	= 0x10FFFF,
};

typedef struct Dir Dir;
struct Dir {
	vlong	length;
};

int	open(char*, int);
int	create(char*, int, int);
long	read(int, void*, long);
long	write(int, void*, long);
int	close(int);
int	dup(int, int);
noreturn void	exits(char*);
noreturn void	sysfatal(char*, ...);
long	time(long*);
char*	ctime(long);
char*	getwd(char*, int);
Dir*	dirfstat(int);
int	chartorune(Rune*, const char*);

/* Torch's (lib/libc/include/libc.h) */
#define ARGBEGIN	for(argv++, argc--; argv[0] != nil && argv[0][0] == '-' && argv[0][1] != 0; argc--, argv++){ \
				char *_args, *_argt = nil; \
				int _argc; \
				_args = &argv[0][1]; \
				if(_args[0] == '-' && _args[1] == 0){ \
					argc--; \
					argv++; \
					break; \
				} \
				_argc = 0; \
				while(*_args != 0 && (_argc = *_args++) != 0) \
					switch(_argc)
#define ARGEND		USED(_argt); USED(_argc); USED(_args); } USED(argv); USED(argc);
#define ARGF()		(_argt = _args, _args = "", (*_argt != 0 ? _argt : argv[1] != nil ? (argc--, *++argv) : nil))
#define ARGC()		_argc
