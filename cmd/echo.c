#include <u.h>
#include <libc.h>

/*
 * echo [-n] [arg...]: the arguments, a blank between each, and a
 * newline unless -n. One write, so a line reaches a pipe whole.
 */

void
main(int argc, char *argv[])
{
	char *buf, *p;
	usize len;
	int nflag, i;

	nflag = 0;
	if(argc > 1 && strcmp(argv[1], "-n") == 0){
		nflag = 1;
		argc--;
		argv++;
	}
	len = 1;
	for(i = 1; i < argc; i++)
		len += strlen(argv[i]) + 1;
	if((buf = malloc(len)) == nil)
		sysfatal("no memory");
	p = buf;
	for(i = 1; i < argc; i++){
		if(i > 1)
			*p++ = ' ';
		strcpy(p, argv[i]);
		p += strlen(p);
	}
	if(!nflag)
		*p++ = '\n';
	if(p > buf && write(1, buf, p - buf) != p - buf){
		fprint(2, "echo: write error: %r\n");
		exits("write error");
	}
	exits(nil);
}
