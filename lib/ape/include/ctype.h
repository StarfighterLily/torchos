/* ctype.h: ASCII's classes; a byte above 0x7f is none of them (a part of UTF-8) */
#ifndef _APE_CTYPE_H
#define _APE_CTYPE_H

int	isalnum(int);
int	isalpha(int);
int	isblank(int);
int	iscntrl(int);
int	isdigit(int);
int	isgraph(int);
int	islower(int);
int	isprint(int);
int	ispunct(int);
int	isspace(int);
int	isupper(int);
int	isxdigit(int);
int	isascii(int);
int	tolower(int);
int	toupper(int);

#endif
