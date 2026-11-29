/*
 * libc.h, the host's: what Torch's libraries built for the host use of
 * Torch's C library, on the host's (host.c; chartorune and its kind are
 * Torch's own lib/libc/utf.c).
 */
#pragma once

enum {
	ERRMAX	= 256,

	UTFmax	= 4,
	Runeself = 0x80,
	Runeerror = 0xFFFD,
	Runemax	= 0x10FFFF,
};

int	chartorune(Rune*, const char*);
int	runetochar(char*, const Rune*);
int	runelen(Rune);
int	fullrune(const char*, int);
int	utflen(const char*);
char*	utfrune(const char*, Rune);

void*	mallocz(usize, int);
char*	strecpy(char*, char*, const char*);
int	snprint(char*, int, const char*, ...) __attribute__((format(printf, 3, 4)));
void	werrstr(const char*, ...) __attribute__((format(printf, 1, 2)));
int	errstr(char*, uint);	/* exchanges the two, as Torch's */
