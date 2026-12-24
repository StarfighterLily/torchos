/*
 * qbefloat.c: QBE's fscanf for the host, its floats read as Torch's ape reads
 * them (qbefloat.h says why). Only the two formats QBE uses for a float are
 * its own; any other goes to the host's vfscanf. The characters taken are
 * those cproc writes for a float (%.17g's digits, signs, '.', 'e', and nan
 * and inf), which is all QBE's language has after a constant's s_ or d_.
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

double	torch_strtod(const char*, char**);	/* dtoa.c's strtod, built for the host under this name */

int
qbe_fscanf(FILE *f, const char *fmt, ...)
{
	char buf[128], *end;
	double d;
	va_list ap;
	int c, n, r;

	va_start(ap, fmt);
	if(strcmp(fmt, "_%f") != 0 && strcmp(fmt, "_%lf") != 0){
		r = vfscanf(f, fmt, ap);
		va_end(ap);
		return r;
	}
	if((c = getc(f)) != '_'){
		if(c != EOF)
			ungetc(c, f);
		va_end(ap);
		return c == EOF ? EOF : 0;
	}
	do
		c = getc(f);
	while(isspace(c));
	n = 0;
	while(c != EOF && (isalnum(c) || c == '.' || c == '+' || c == '-') && n < (int)sizeof buf - 1){
		buf[n++] = c;
		c = getc(f);
	}
	if(c != EOF)
		ungetc(c, f);
	buf[n] = 0;
	d = torch_strtod(buf, &end);
	if(end == buf || *end != 0){
		va_end(ap);
		return 0;
	}
	if(fmt[2] == 'f')
		*va_arg(ap, float*) = (float)d;
	else
		*va_arg(ap, double*) = d;
	va_end(ap);
	return 1;
}
