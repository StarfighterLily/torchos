#include <u.h>
#include <libc.h>

/*
 * sleep seconds: wait that long. The seconds may have a fraction
 * (sleep 0.25), to the millisecond.
 */

void
main(int argc, char *argv[])
{
	char *p;
	long ms, scale;

	if(argc != 2){
		fprint(2, "usage: sleep seconds\n");
		exits("usage");
	}
	ms = strtol(argv[1], &p, 10) * 1000;
	if(*p == '.')
		for(p++, scale = 100; *p >= '0' && *p <= '9'; p++, scale /= 10)
			ms += (*p - '0') * scale;
	if(*p != 0 || ms < 0){
		fprint(2, "sleep: %s: not a number of seconds\n", argv[1]);
		exits("usage");
	}
	sleep(ms);
	exits(nil);
}
