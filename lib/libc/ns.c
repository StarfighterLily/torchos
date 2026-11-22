#include <u.h>
#include <libc.h>

/*
 * newns and addns (docs/files.md, "The default namespace"): a namespace
 * built from a file of commands as rc would type them, one per line,
 * which is also what /proc/n/ns reads. bind [-abcC] new old, mount
 * [-abcC] server old [spec] (server a file to open, a post in /srv) and
 * unmount [new] old; # starts a comment outside quotes. A line that fails is
 * reported on fd 2 and the rest still run. newns starts from a clean
 * namespace (rfork(RFCNAMEG)), addns adds to the one there is; user is
 * Plan 9's argument, and means nothing with one owner (D7).
 */

enum {
	Nsmax	= 64*1024,	/* the most of a namespace file read */
	Nargs	= 8,
};

/* the flags in -abcC; -1 if there's a letter that isn't one */
static int
mflags(char *s)
{
	int flag;

	flag = MREPL;
	for(s++; *s != 0; s++)
		switch(*s){
		case 'a':
			flag = (flag & ~MORDER) | MAFTER;
			break;
		case 'b':
			flag = (flag & ~MORDER) | MBEFORE;
			break;
		case 'c':
			flag |= MCREATE;
			break;
		case 'C':
			flag |= MCACHE;
			break;
		default:
			return -1;
		}
	return flag;
}

/* end the line at its first # outside quotes */
static void
uncomment(char *s)
{
	int q;

	q = 0;
	for(; *s != 0; s++){
		if(*s == '\'')
			q = !q;
		else if(*s == '#' && !q){
			*s = 0;
			return;
		}
	}
}

/* one line's command; 0, or -1 with the error string set */
static int
nscmd(char **f, int n)
{
	int flag, fd, r;

	if(strcmp(f[0], "bind") == 0){
		flag = MREPL;
		if(n > 1 && f[1][0] == '-'){
			if((flag = mflags(f[1])) < 0){
				werrstr("bad option %s", f[1]);
				return -1;
			}
			f++;
			n--;
		}
		if(n != 3){
			werrstr("usage: bind [-abcC] new old");
			return -1;
		}
		return bind(f[1], f[2], flag);
	}
	if(strcmp(f[0], "mount") == 0){
		flag = MREPL;
		if(n > 1 && f[1][0] == '-'){
			if((flag = mflags(f[1])) < 0){
				werrstr("bad option %s", f[1]);
				return -1;
			}
			f++;
			n--;
		}
		if(n != 3 && n != 4){
			werrstr("usage: mount [-abcC] server old [spec]");
			return -1;
		}
		if((fd = open(f[1], ORDWR)) < 0)
			return -1;
		r = mount(fd, -1, f[2], flag, n == 4 ? f[3] : "");
		close(fd);
		return r;
	}
	if(strcmp(f[0], "unmount") == 0){
		if(n == 2)
			return unmount(nil, f[1]);
		if(n == 3)
			return unmount(f[1], f[2]);
		werrstr("usage: unmount [new] old");
		return -1;
	}
	werrstr("unknown command %s", f[0]);
	return -1;
}

int
addns(char *user, char *file)
{
	char *buf, *line, *next, *f[Nargs];
	long n, k;
	int fd, nf, lineno, r;

	USED(user);
	if((fd = open(file, OREAD)) < 0)
		return -1;
	buf = malloc(Nsmax + 1);
	if(buf == nil){
		close(fd);
		return -1;
	}
	n = 0;
	while(n < Nsmax && (k = read(fd, buf + n, Nsmax - n)) > 0)
		n += k;
	close(fd);
	buf[n] = 0;
	r = 0;
	lineno = 0;
	for(line = buf; line != nil && *line != 0; line = next){
		lineno++;
		next = strchr(line, '\n');
		if(next != nil)
			*next++ = 0;
		uncomment(line);
		nf = tokenize(line, f, nelem(f));
		if(nf == 0)
			continue;
		if(nscmd(f, nf) < 0){
			fprint(2, "%s:%d: %s: %r\n", file, lineno, f[0]);
			r = -1;
		}
	}
	free(buf);
	return r;
}

int
newns(char *user, char *file)
{
	if(rfork(RFCNAMEG) < 0)
		return -1;
	return addns(user, file);
}
