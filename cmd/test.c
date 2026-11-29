#include <u.h>
#include <libc.h>

/*
 * test expr: the status is whether expr is so, for rc's if and while
 * (Plan 9's). Precedence, loosest first: -o, -a, !, the primaries.
 */

static char **av;
static int ac, at;

static int	or(void);

static noreturn void
wrong(char *what, char *where)
{
	fprint(2, "test: %s%s%s\n", what, where != nil ? ": " : "", where != nil ? where : "");
	exits("usage");
}

static char*
next(void)
{
	if(at >= ac)
		wrong("something is missing after", ac > 0 ? av[ac-1] : nil);
	return av[at++];
}

static int
is(char *s)
{
	if(at < ac && strcmp(av[at], s) == 0){
		at++;
		return 1;
	}
	return 0;
}

static long
number(char *s)
{
	char *e;
	long n;

	n = strtol(s, &e, 10);
	if(*s == 0 || *e != 0)
		wrong("not a number", s);
	return n;
}

static int
mode(char *name, u32 bits)
{
	Dir d;

	return dirstat(name, &d) == 0 && (d.mode & bits) != 0;
}

/* whether a file can be opened so; a directory is looked at, since it can't be opened to write */
static int
can(char *name, int how, u32 bit)
{
	Dir d;
	int fd;

	if(dirstat(name, &d) < 0)
		return 0;
	if(d.mode & DMDIR)
		return (d.mode & bit) != 0;
	if(how == OEXEC)
		return (d.mode & bit) != 0;
	if((fd = open(name, how)) < 0)
		return 0;
	close(fd);
	return 1;
}

static int
unary(char *op, int *v)
{
	char *s;
	Dir d;

	if(op[0] != '-' || op[1] == 0 || op[2] != 0 || strchr("defnrswxzAL", op[1]) == nil)
		return 0;
	/* an operator as a word by itself: test -n */
	if(at >= ac)
		return 0;
	s = next();
	switch(op[1]){
	case 'e':
		*v = dirstat(s, &d) == 0;
		break;
	case 'd':
		*v = mode(s, DMDIR);
		break;
	case 'f':
		*v = dirstat(s, &d) == 0 && !(d.mode & DMDIR);
		break;
	case 'r':
		*v = can(s, OREAD, 0400);
		break;
	case 'w':
		*v = can(s, OWRITE, 0200);
		break;
	case 'x':
		*v = can(s, OEXEC, 0100);
		break;
	case 's':
		*v = dirstat(s, &d) == 0 && d.length > 0;
		break;
	case 'A':
		*v = mode(s, DMAPPEND);
		break;
	case 'L':
		*v = mode(s, DMEXCL);
		break;
	case 'n':
		*v = s[0] != 0;
		break;
	case 'z':
		*v = s[0] == 0;
		break;
	}
	return 1;
}

static int
binary(char *a, char *op, int *v)
{
	char *b;
	Dir da, db;
	u64 path;
	u32 dev, mtime;
	u16 type;
	long x, y;

	if(strcmp(op, "=") == 0 || strcmp(op, "!=") == 0){
		at++;
		b = next();
		*v = (strcmp(a, b) == 0) == (op[0] == '=');
		return 1;
	}
	if(strcmp(op, "-nt") == 0 || strcmp(op, "-ot") == 0 || strcmp(op, "-same") == 0){
		at++;
		b = next();
		*v = 0;
		if(dirstat(a, &da) < 0)
			return 1;
		path = da.qid.path;
		dev = da.dev;
		type = da.type;
		mtime = da.mtime;
		if(dirstat(b, &db) < 0)
			return 1;
		if(op[1] == 's')
			*v = path == db.qid.path && dev == db.dev && type == db.type;
		else
			*v = op[1] == 'n' ? mtime > db.mtime : mtime < db.mtime;
		return 1;
	}
	if(strcmp(op, "-eq") != 0 && strcmp(op, "-ne") != 0 && strcmp(op, "-lt") != 0 && strcmp(op, "-le") != 0
	&& strcmp(op, "-gt") != 0 && strcmp(op, "-ge") != 0)
		return 0;
	at++;
	x = number(a);
	y = number(next());
	switch(op[1]<<8 | op[2]){
	case 'e'<<8 | 'q':
		*v = x == y;
		break;
	case 'n'<<8 | 'e':
		*v = x != y;
		break;
	case 'l'<<8 | 't':
		*v = x < y;
		break;
	case 'l'<<8 | 'e':
		*v = x <= y;
		break;
	case 'g'<<8 | 't':
		*v = x > y;
		break;
	default:
		*v = x >= y;
		break;
	}
	return 1;
}

static int
primary(void)
{
	char *s;
	int v;

	if(is("!"))
		return !primary();
	s = next();
	/* what a binary operator follows is its operand, whatever it looks like */
	if(at < ac && binary(s, av[at], &v))
		return v;
	if(strcmp(s, "(") == 0){
		v = or();
		if(!is(")"))
			wrong("( with no )", nil);
		return v;
	}
	if(unary(s, &v))
		return v;
	return s[0] != 0;
}

static int
and(void)
{
	int v;

	v = primary();
	while(is("-a"))
		v &= primary();
	return v;
}

static int
or(void)
{
	int v;

	v = and();
	while(is("-o"))
		v |= and();
	return v;
}

void
main(int argc, char *argv[])
{
	int v;

	av = argv + 1;
	ac = argc - 1;
	if(ac == 0)
		exits("false");
	v = or();
	if(at < ac)
		wrong("what is this", av[at]);
	exits(v ? nil : "false");
}
