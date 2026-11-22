#include <u.h>
#include <libc.h>

/*
 * read [-m] [-n lines] [file]: copy one line of standard input (or the
 * file) to standard output, and no more, so that a shell can take one
 * line from a stream and leave the rest; with -n, that many lines. A
 * line is read a byte at a time, since anything read past its end would
 * be lost to the next reader. With -m each line is a message instead:
 * what one read gives, as from /dev/kbd or #m/mouse, whose reads give
 * one event each. Plan 9's read; the status is "eof" if nothing was read.
 */

static char buf[8192];

static void
usage(void)
{
	fprint(2, "usage: read [-m] [-n lines] [file]\n");
	exits("usage");
}

/* one line, or one message; the length, 0 at the end */
static long
readline(int fd, int msg)
{
	long n, k;

	if(msg)
		return read(fd, buf, sizeof buf);
	for(n = 0; n < (long)sizeof buf; n++){
		k = read(fd, buf + n, 1);
		if(k < 0)
			return n > 0 ? n : -1;
		if(k == 0)
			break;
		if(buf[n] == '\n')
			return n + 1;
	}
	return n;
}

void
main(int argc, char *argv[])
{
	long lines, n, i;
	int fd, msg;
	char *p;

	msg = 0;
	lines = 1;
	ARGBEGIN{
	case 'm':
		msg = 1;
		break;
	case 'n':
		lines = strtol(EARGF(usage()), &p, 10);
		if(*p != 0 || lines < 0)
			usage();
		break;
	default:
		usage();
	}ARGEND
	if(argc > 1)
		usage();
	fd = 0;
	if(argc == 1 && (fd = open(argv[0], OREAD)) < 0){
		fprint(2, "read: %s: %r\n", argv[0]);
		exits("open");
	}
	for(i = 0; i < lines; i++){
		n = readline(fd, msg);
		if(n < 0){
			fprint(2, "read: %r\n");
			exits("read");
		}
		if(n == 0)
			exits(i == 0 ? "eof" : nil);
		if(write(1, buf, n) != n){
			fprint(2, "read: write error: %r\n");
			exits("write");
		}
	}
	exits(nil);
}
