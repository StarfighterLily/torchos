#include <u.h>
#include <libc.h>
#include <sec.h>

/*
 * carry: run a command on another of the owner's machines with this
 * terminal (docs/network.md, "What travels"; carry(1)), Plan 9's cpu.
 *
 *	carry [-k keys] [-h address] machine [cmd [arg...]]
 *	carry -s [cmd [arg...]]
 *
 * The first makes a sealed call to machine for the carry service and
 * serves it this namespace, as export does, on the link. The other end,
 * seal running carry -s there, mounts that at /mnt/term, binds this
 * terminal's /dev/cons, consctl, kbd and mouse over its own, and runs cmd
 * with rc (rc -i with none). When it ends, so does the link, and carry.
 */

static void
usage(void)
{
	fprint(2, "usage: carry [-k keys] [-h address] machine [cmd [arg...]]\n\tcarry -s [cmd [arg...]]\n");
	exits("usage");
}

/* the words as rc would take them back: each quoted */
static char*
quoted(int argc, char **argv)
{
	char *s, *p, *q;
	int n, i;

	n = 1;
	for(i = 0; i < argc; i++)
		n += 2*strlen(argv[i]) + 3;
	if((s = malloc(n)) == nil)
		sysfatal("out of memory");
	p = s;
	for(i = 0; i < argc; i++){
		if(i > 0)
			*p++ = ' ';
		*p++ = '\'';
		for(q = argv[i]; *q != 0; q++){
			if(*q == '\'')
				*p++ = '\'';
			*p++ = *q;
		}
		*p++ = '\'';
	}
	*p = 0;
	return s;
}

/* the far end: what the caller serves is its terminal */
static void
answer(int argc, char **argv)
{
	static char *files[] = {"cons", "consctl", "kbd", "mouse"};
	char from[64], to[64], *cmd, *args[5];
	Dir d;
	int i, fd;

	rfork(RFNAMEG);
	if(mount(0, -1, "/mnt/term", MREPL, "") < 0)
		sysfatal("mount /mnt/term: %r");
	for(i = 0; i < (int)nelem(files); i++){
		snprint(from, sizeof from, "/mnt/term/dev/%s", files[i]);
		snprint(to, sizeof to, "/dev/%s", files[i]);
		if(dirstat(from, &d) == 0 && dirstat(to, &d) == 0)
			bind(from, to, MREPL);
	}
	if((fd = open("/dev/cons", ORDWR)) < 0)
		sysfatal("/dev/cons: %r");
	dup(fd, 0);
	dup(fd, 1);
	dup(fd, 2);
	if(fd > 2)
		close(fd);
	args[0] = "rc";
	if(argc == 0){
		args[1] = "-i";
		args[2] = nil;
	}else{
		cmd = quoted(argc, argv);
		args[1] = "-c";
		args[2] = cmd;
		args[3] = nil;
	}
	exec("/bin/rc", args);
	sysfatal("/bin/rc: %r");
}

void
main(int argc, char **argv)
{
	char *keys, *addr, *svc, *cmd, *args[3];
	Handshake h;
	int fd, far;

	argv0 = "carry";
	keys = "/n/keys";
	addr = nil;
	far = 0;
	ARGBEGIN{
	case 'k':
		keys = EARGF(usage());
		break;
	case 'h':
		addr = EARGF(usage());
		break;
	case 's':
		far = 1;
		break;
	default:
		usage();
	}ARGEND
	if(far){
		answer(argc, argv);
		exits(nil);
	}
	if(argc < 1)
		usage();
	cmd = argc > 1 ? quoted(argc-1, argv+1) : "";
	svc = malloc(strlen(cmd) + 8);
	if(svc == nil)
		sysfatal("out of memory");
	strcpy(svc, "carry ");
	strcat(svc, cmd);
	if((fd = sealdial(keys, argv[0], addr, svc, &h)) < 0)
		sysfatal("%s: %r", argv[0]);
	dup(fd, 0);
	dup(fd, 1);
	if(fd > 1)
		close(fd);
	args[0] = "export";
	args[1] = "-s";
	args[2] = nil;
	exec("/bin/export", args);
	sysfatal("/bin/export: %r");
}
