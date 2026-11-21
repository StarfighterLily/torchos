#include <u.h>
#include <libc.h>

/*
 * mkdir [-p] dir...: make directories; -p makes the ones above as
 * needed and doesn't mind one that's there. On a read-only root (#R,
 * N3) every one fails, and says why.
 */

static char *status;

static int
isdir(char *name)
{
	Dir d;

	return dirstat(name, &d) == 0 && (d.mode & DMDIR) != 0;
}

static int
makedir(char *name)
{
	int fd;

	if((fd = create(name, OREAD|OEXCL, DMDIR|0777)) < 0)
		return -1;
	close(fd);
	return 0;
}

/* each directory down to name, making the ones that aren't there */
static int
makepath(char *name)
{
	char *p;

	for(p = name + 1; *p != 0; p++){
		if(*p != '/')
			continue;
		*p = 0;
		if(!isdir(name) && makedir(name) < 0){
			*p = '/';
			return -1;
		}
		*p = '/';
	}
	if(isdir(name))
		return 0;
	return makedir(name);
}

void
main(int argc, char *argv[])
{
	int pflag, i, r;

	pflag = 0;
	ARGBEGIN{
	case 'p':
		pflag = 1;
		break;
	default:
		fprint(2, "usage: mkdir [-p] dir...\n");
		exits("usage");
	}ARGEND
	if(argc == 0){
		fprint(2, "usage: mkdir [-p] dir...\n");
		exits("usage");
	}
	for(i = 0; i < argc; i++){
		r = pflag ? makepath(argv[i]) : makedir(argv[i]);
		if(r < 0){
			fprint(2, "mkdir: %s: %r\n", argv[i]);
			status = "errors";
		}
	}
	exits(status);
}
