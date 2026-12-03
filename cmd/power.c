#include <u.h>
#include <libc.h>

/*
 * power: the battery and the like, and turning the machine off (power(1)).
 *
 *	power [off | reboot]
 *
 * Alone it prints /dev/power's facts without the # each begins with.
 */

static char *file = "/dev/power";

static void
usage(void)
{
	fprint(2, "usage: power [off | reboot]\n");
	exits("usage");
}

void
main(int argc, char *argv[])
{
	char buf[1024], *p, *e;
	int fd, n, i;

	ARGBEGIN{
	default:
		usage();
	}ARGEND
	if(argc > 1)
		usage();
	if(argc == 1){
		if(strcmp(argv[0], "off") != 0 && strcmp(argv[0], "reboot") != 0)
			usage();
		if((fd = open(file, OWRITE)) < 0)
			sysfatal("%s: %r", file);
		if(fprint(fd, "%s", argv[0]) < 0)
			sysfatal("%s: %r", file);
		exits(nil);
	}
	if((fd = open(file, OREAD)) < 0)
		sysfatal("%s: %r", file);
	for(n = 0; n < (int)sizeof buf - 1 && (i = read(fd, buf + n, sizeof buf - 1 - n)) > 0; n += i)
		;
	buf[n] = 0;
	for(p = buf; *p != 0; p = e){
		for(e = p; *e != 0 && *e != '\n'; e++)
			;
		if(*e == '\n')
			*e++ = 0;
		if(p[0] == '#' && p[1] == ' ')
			print("%s\n", p + 2);
	}
	if(n == 0)
		print("no battery, adapter or lid that's known of\n");
	exits(nil);
}
