#include <u.h>
#include <libc.h>

/*
 * tee [-a] [file...]: standard input to standard output, and to each
 * file, or with -a to its end.
 */

static char buf[8192];

void
main(int argc, char *argv[])
{
	Dir d;
	char *status;
	int *fd, aflag;
	long n;

	aflag = 0;
	ARGBEGIN{
	case 'a':
		aflag = 1;
		break;
	default:
		fprint(2, "usage: tee [-a] [file...]\n");
		exits("usage");
	}ARGEND
	status = nil;
	if((fd = malloc((argc + 1)*sizeof *fd)) == nil)
		sysfatal("out of memory");
	for(int i = 0; i < argc; i++){
		if(aflag && dirstat(argv[i], &d) == 0){
			if((fd[i] = open(argv[i], OWRITE)) >= 0)
				seek(fd[i], 0, 2);
		}else
			fd[i] = create(argv[i], OWRITE, 0666);
		if(fd[i] < 0){
			fprint(2, "tee: %s: %r\n", argv[i]);
			status = "errors";
		}
	}
	while((n = read(0, buf, sizeof buf)) > 0){
		/* a file that fails is given up, the others go on */
		for(int i = 0; i < argc; i++)
			if(fd[i] >= 0 && write(fd[i], buf, n) != n){
				fprint(2, "tee: %s: %r\n", argv[i]);
				status = "errors";
				close(fd[i]);
				fd[i] = -1;
			}
		if(write(1, buf, n) != n)
			sysfatal("write error: %r");
	}
	if(n < 0)
		sysfatal("error reading: %r");
	exits(status);
}
