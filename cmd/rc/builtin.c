#include "rc.h"

/*
 * builtin.c: the commands rc does itself, because a child couldn't:
 * cd, exit, . (run a file in this shell), eval, shift, wait, and whatis.
 */

static void
bcd(Word *a)
{
	Word *home;
	char *dir;

	a = a->next;
	if(count(a) > 1){
		fprint(2, "usage: cd [directory]\n");
		setstatus("usage");
		return;
	}
	if(a != nil)
		dir = a->s;
	else if((home = getvar("home")) != nil)
		dir = home->s;
	else
		dir = "/";
	if(chdir(dir) < 0){
		fprint(2, "cd: %s: %r\n", dir);
		setstatus("can't cd");
		return;
	}
	setstatus("");
}

static void
bexit(Word *a)
{
	if(a->next != nil)
		setstatus(a->next->s);
	exits(getstatus());
}

/* read and run commands from io until it ends, in this shell */
static void
runio(Io *io)
{
	Node *n;
	void *mark;
	int eof;

	pushio(io);
	mark = tmark();
	for(;;){
		n = parseline(&eof);
		if(n == nil && eof)
			break;
		if(n != nil)
			run(n);
		trelease(mark);
	}
	popio();
}

/* the file's commands in this shell, with $* the args */
void
runfile(char *file, Word *args)
{
	int fd, d;

	if((fd = open(file, OREAD)) < 0){
		fprint(2, "rc: %s: %r\n", file);
		setstatus("can't open");
		return;
	}
	d = undodepth();
	localvar("*", args);
	runio(newio(fd, nil, 0));
	undo(d);
}

/* . file [arg...] */
static void
bdot(Word *a)
{
	a = a->next;
	if(a == nil){
		fprint(2, "usage: . file [arg...]\n");
		setstatus("usage");
		return;
	}
	runfile(a->s, a->next);
}

void
runstring(char *s)
{
	runio(newio(-1, s, 0));
}

static void
beval(Word *a)
{
	runstring(flatten(a->next, " "));
}

static void
bshift(Word *a)
{
	Word *w;
	int n;

	n = a->next != nil ? atoi(a->next->s) : 1;
	w = getvar("*");
	for(; n > 0 && w != nil; n--)
		w = w->next;
	if(n > 0){
		fprint(2, "rc: shift: not that many arguments\n");
		setstatus("shift");
		return;
	}
	setvar("*", w);
	setstatus("");
}

/* wait [pid]: for that child, or for every child there is */
static void
bwait(Word *a)
{
	if(a->next != nil){
		if(waitfor(atoi(a->next->s)) < 0)
			setstatus("");
		return;
	}
	while(waitany() >= 0)
		;
}

/* whatis name...: what each is, as rc would run it; a variable or a function as what makes it again */
static void
bwhatis(Word *a)
{
	char *status;
	Word *v, *w;
	Fn *f;
	Dir d;

	status = "";
	for(a = a->next; a != nil; a = a->next){
		if((v = getvar(a->s)) != nil || lookvar(a->s) != nil){
			print("%s=(", a->s);
			for(w = v; w != nil; w = w->next)
				print("%s%s", w != v ? " " : "", quoteword(w->s));
			print(")\n");
		}else if((f = lookfn(a->s)) != nil)
			print("%s", f->text);
		else if(lookbuiltin(a->s) != nil)
			print("builtin %s\n", a->s);
		else if(strchr(a->s, '/') == nil && dirstat(flatten(newword("/bin", newword(a->s, nil)), "/"), &d) == 0)
			print("/bin/%s\n", a->s);
		else{
			fprint(2, "%s: not found\n", a->s);
			status = "not found";
		}
	}
	setstatus(status);
}

static struct {
	char	*name;
	Builtin	*f;
} builtins[] = {
	{"cd",		bcd},
	{"exit",	bexit},
	{".",		bdot},
	{"eval",	beval},
	{"shift",	bshift},
	{"wait",	bwait},
	{"whatis",	bwhatis},
};

Builtin*
lookbuiltin(const char *name)
{
	int i;

	for(i = 0; i < (int)nelem(builtins); i++)
		if(strcmp(builtins[i].name, name) == 0)
			return builtins[i].f;
	return nil;
}
