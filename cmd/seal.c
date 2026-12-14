#include <u.h>
#include <libc.h>
#include <sec.h>

/*
 * seal: the answering end of a sealed link (docs/network.md, "Sealed
 * links"; seal(8)), which listen runs for each call to the torch port:
 *
 *	listen tcp!*!torch seal -s
 *
 * With the call as its standard input and output, it answers the KK
 * handshake through Tinderbox (-k keys, /n/keys), which says which paired
 * machine called, or refuses one that isn't; reads the service asked for;
 * and runs it with the plaintext as its standard input and output, and
 * $peer and $profile the machine's name and the export profile it's given:
 *
 *	export		export -s -n /lib/export/$profile
 *	carry [cmd]	carry -s, cmd run with the caller's terminal
 *	ash		ash store: the caller's snapshots into /adm/ash's arena
 */

static char *keys = "/n/keys";

static void
usage(void)
{
	fprint(2, "usage: seal [-k keys] -s\n");
	exits("usage");
}

/* the export profile Tinderbox keeps for the peer */
static char*
profile(char *name)
{
	static char prof[Namelen];
	char path[128], *buf, *lines[128], *f[4];
	int fd, n, k, i;

	snprint(path, sizeof path, "%s/peers", keys);
	if((fd = open(path, OREAD)) < 0)
		return nil;
	buf = malloc(16*1024);
	if(buf == nil){
		close(fd);
		return nil;
	}
	for(n = 0; n < 16*1024-1 && (k = read(fd, buf+n, 16*1024-1-n)) > 0; n += k)
		;
	close(fd);
	buf[n] = 0;
	n = getfields(buf, lines, nelem(lines), 1, "\n");
	for(i = 0; i < n; i++)
		if(tokenize(lines[i], f, nelem(f)) == 3 && strcmp(f[0], name) == 0){
			strecpy(prof, prof + sizeof prof, f[2]);
			free(buf);
			return prof;
		}
	free(buf);
	return nil;
}

static void
refuse(Handshake *h, char *why)
{
	sealrec(0, &h->send, (uchar*)why, strlen(why));
	sysfatal("%s: %s", h->name, why);
}

void
main(int argc, char **argv)
{
	char svc[256], nsfile[64], *f[8], *prof, *args[12];
	Handshake h;
	int answer, n, nf, p[2], i;

	argv0 = "seal";
	answer = 0;
	ARGBEGIN{
	case 'k':
		keys = EARGF(usage());
		break;
	case 's':
		answer = 1;
		break;
	default:
		usage();
	}ARGEND
	if(!answer || argc != 0)
		usage();

	if(handshake(keys, "answer kk", 0, &h) < 0)
		sysfatal("handshake: %r");
	if((n = openrec(0, &h.recv, (uchar*)svc, sizeof svc - 1)) < 0)
		sysfatal("%s: %r", h.name);
	svc[n] = 0;
	nf = tokenize(svc, f, nelem(f));
	if(nf == 0)
		refuse(&h, "no service asked for");
	if((prof = profile(h.name)) == nil)
		refuse(&h, "not a paired machine");
	snprint(nsfile, sizeof nsfile, "/lib/export/%s", prof);
	n = 0;
	if(strcmp(f[0], "export") == 0 && nf == 1){
		args[n++] = "/bin/export";
		args[n++] = "-s";
		args[n++] = "-n";
		args[n++] = nsfile;
	}else if(strcmp(f[0], "carry") == 0){
		args[n++] = "/bin/carry";
		args[n++] = "-s";
		for(i = 1; i < nf && n < (int)nelem(args)-1; i++)
			args[n++] = f[i];
	}else if(strcmp(f[0], "ash") == 0 && nf == 1){
		args[n++] = "/bin/ash";
		args[n++] = "store";
	}else
		refuse(&h, "no such service");
	args[n] = nil;
	if(sealrec(0, &h.send, (uchar*)"ok", 2) < 0)
		sysfatal("%s: %r", h.name);

	putenv("peer", h.name);
	putenv("profile", prof);
	if(pipe(p) < 0)
		sysfatal("pipe: %r");
	if(sealrelay(p[1], 0, &h) < 0)
		sysfatal("sealrelay: %r");
	crypto_wipe(&h.send, sizeof h.send);
	crypto_wipe(&h.recv, sizeof h.recv);
	close(p[1]);
	dup(p[0], 0);
	dup(p[0], 1);
	close(p[0]);
	exec(args[0], args);
	sysfatal("%s: %r", args[0]);
}
