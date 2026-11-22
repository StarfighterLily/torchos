#include <u.h>
#include <libc.h>

/*
 * rm [-fr] file...: remove files (Plan 9's). -r removes a directory and
 * everything in it, the contents first; -f says nothing of files that
 * can't be removed. A post in /srv is removed like a file, which drops
 * the server's connection it held.
 */

static char *status;
static int fflag, rflag;

static void
err(char *name)
{
	if(!fflag){
		fprint(2, "rm: %s: %r\n", name);
		status = "errors";
	}
}

static void
rmtree(char *name)
{
	Dir *d;
	char *s;
	long n;
	int fd;

	if((fd = open(name, OREAD)) < 0){
		err(name);
		return;
	}
	n = dirread(fd, &d);
	close(fd);
	for(long i = 0; i < n; i++){
		if((s = smprint("%s/%s", name, d[i].name)) == nil)
			sysfatal("out of memory");
		if(d[i].mode & DMDIR)
			rmtree(s);
		else if(remove(s) < 0)
			err(s);
		free(s);
	}
	free(d);
	if(remove(name) < 0)
		err(name);
}

void
main(int argc, char *argv[])
{
	Dir d;

	ARGBEGIN{
	case 'f':
		fflag = 1;
		break;
	case 'r':
		rflag = 1;
		break;
	default:
		fprint(2, "usage: rm [-fr] file...\n");
		exits("usage");
	}ARGEND
	for(int i = 0; i < argc; i++){
		if(remove(argv[i]) == 0)
			continue;
		if(rflag && dirstat(argv[i], &d) == 0 && (d.mode & DMDIR))
			rmtree(argv[i]);
		else
			err(argv[i]);
	}
	exits(status);
}
