#include <u.h>
#include <libc.h>

/*
 * notes: notes caught and not (Flare's notes, for the native kernel). Each
 * case runs in a child, whose end is reported. The last waits for ^C
 * typed at the console.
 */

static char buf[512];
static volatile int caught;
static char last[128];

/* a fault's note with the pc cut off where it's in this program, which moves with its build */
static char*
nopc(char *s)
{
	char *p;

	p = strstr(s, " pc=0x4");
	if(p != nil){
		p[0] = '\'';
		p[1] = 0;
	}
	return s;
}

/* the next child's status, after pid utime stime realtime */
static char*
waitfor(int pid)
{
	char *p;
	int n;

	n = await(buf, sizeof buf - 1);
	if(n < 0){
		snprint(buf, sizeof buf, "await: %r");
		return buf;
	}
	buf[n] = 0;
	if(atoi(buf) != pid)
		print("waitfor: wanted %d, got %s\n", pid, buf);
	p = buf;
	for(int f = 0; f < 4 && *p != 0; f++){
		while(*p != ' ' && *p != 0)
			p++;
		while(*p == ' ')
			p++;
	}
	return p;
}

static void
cont(void *u, char *note)
{
	USED(u);
	caught++;
	strecpy(last, last + sizeof last, note);
	noted(NCONT);
}

static void
dflt(void *u, char *note)
{
	USED(u);
	USED(note);
	noted(NDFLT);
}

static void
faulty(void *u, char *note)
{
	USED(u);
	USED(note);
	*(volatile int*)0 = 1;
}

static void
returns(void *u, char *note)
{
	USED(u);
	USED(note);
}

static int
child(void)
{
	return rfork(RFPROC|RFFDG);
}

void
main(int argc, char **argv)
{
	int pid, fd;
	long n;

	USED(argc);
	USED(argv);

	print("noted outside a handler: %d %r\n", noted(NCONT));

	/* an alarm interrupts a sleep, and is caught */
	if((pid = child()) == 0){
		notify(cont);
		alarm(100);
		n = sleep(5000);
		print("sleep after the alarm: %ld %r; caught %d: %s\n", n, caught, last);
		print("alarm with none set: %ld\n", alarm(0));
		alarm(10000);
		n = alarm(0);
		print("alarm cancelled with about 10 s left: %s\n", n > 9000 && n <= 10000 ? "ok" : "bad");
		exits(nil);
	}
	print("caught: %s\n", waitfor(pid));

	/* noted(NDFLT): the process ends with the note */
	if((pid = child()) == 0){
		notify(dflt);
		alarm(50);
		sleep(5000);
		exits("survived");
	}
	print("noted NDFLT: %s\n", waitfor(pid));

	/* no handler: the same */
	if((pid = child()) == 0){
		alarm(50);
		sleep(5000);
		exits("survived");
	}
	print("no handler: %s\n", waitfor(pid));

	/* a fault in the handler ends the process */
	if((pid = child()) == 0){
		notify(faulty);
		alarm(50);
		sleep(5000);
		exits("survived");
	}
	print("a fault in the handler: %s\n", nopc(waitfor(pid)));

	/* a handler that returns instead of calling noted returns to 0 */
	if((pid = child()) == 0){
		notify(returns);
		alarm(50);
		sleep(5000);
		exits("survived");
	}
	print("a handler that returns: %s\n", waitfor(pid));

	/* a caught fault: the handler sees it, and noted(NCONT) would only fault again, so it ends */
	if((pid = child()) == 0){
		notify(dflt);
		*(volatile int*)0 = 1;
		exits("survived");
	}
	print("a fault with a handler: %s\n", nopc(waitfor(pid)));

	/* ^C at the console: a child in a note group of its own takes the console and waits */
	if((pid = rfork(RFPROC|RFFDG|RFNOTEG)) == 0){
		fd = open("/dev/cons", OREAD);
		notify(cont);
		print("waiting for ^C\n");
		n = read(fd, buf, sizeof buf);
		print("read: %ld %r; caught %d: %s\n", n, caught, last);
		exits(nil);
	}
	print("^C: %s\n", waitfor(pid));
	exits(nil);
}
