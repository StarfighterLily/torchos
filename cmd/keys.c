#include <u.h>
#include <libc.h>

/*
 * keys: put the console in raw mode and show each key as it comes, as
 * the bytes one read of /dev/cons gives, in hex, until q is typed; then
 * leave raw mode. For the tests: what the line discipline hands a program
 * that edits for itself.
 */

static int ctl;

static void
rawmode(char *s)
{
	if(write(ctl, s, strlen(s)) < 0){
		fprint(2, "keys: /dev/consctl: %r\n");
		exits("consctl");
	}
}

/* a note (an interrupt cannot come from the keyboard in raw mode, but kill can) leaves the console as it was */
static void
onnote(void *u, char *msg)
{
	USED(u);
	USED(msg);
	rawmode("rawoff");
	noted(NDFLT);
}

void
main(int argc, char *argv[])
{
	char buf[UTFmax];
	long n;

	USED(argv);
	if(argc != 1){
		fprint(2, "usage: keys\n");
		exits("usage");
	}
	if((ctl = open("/dev/consctl", OWRITE)) < 0){
		fprint(2, "keys: /dev/consctl: %r\n");
		exits("consctl");
	}
	notify(onnote);
	rawmode("rawon");
	while((n = read(0, buf, sizeof buf)) > 0 && buf[0] != 'q')
		for(long i = 0; i < n; i++)
			print("%02x%s", (uchar)buf[i], i < n-1 ? " " : "\n");
	rawmode("rawoff");
	exits(nil);
}
