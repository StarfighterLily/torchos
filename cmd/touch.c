#include <u.h>
#include <libc.h>

/*
 * touch [-c] [-t time] file...: set each file's time written to now, or
 * to time (seconds since 1970), making it, empty, if it isn't there
 * (not with -c).
 */

static noreturn void
usage(void)
{
	fprint(2, "usage: touch [-c] [-t time] file...\n");
	exits("usage");
}

void
main(int argc, char *argv[])
{
	char *status, *t;
	int cflag, fd;
	long now;
	Dir d, old;

	cflag = 0;
	now = time(nil);
	ARGBEGIN{
	case 'c':
		cflag = 1;
		break;
	case 't':
		t = EARGF(usage());
		now = strtol(t, &t, 10);
		if(*t != 0)
			usage();
		break;
	default:
		usage();
	}ARGEND
	if(argc == 0)
		usage();
	status = nil;
	for(int i = 0; i < argc; i++){
		nulldir(&d);
		d.mtime = now;
		if(dirwstat(argv[i], &d) == 0)
			continue;
		if(!cflag && dirstat(argv[i], &old) < 0 && (fd = create(argv[i], OREAD, 0666)) >= 0){
			if(dirfwstat(fd, &d) == 0){
				close(fd);
				continue;
			}
			close(fd);
		}
		fprint(2, "touch: %s: %r\n", argv[i]);
		status = "errors";
	}
	exits(status);
}
