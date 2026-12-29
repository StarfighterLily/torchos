#include "rc.h"

/*
 * var.c: variables and functions. A variable is a list; $1, $2... are
 * the elements of $*. The environment is /env (#e), a file per
 * variable holding its elements each ended by a 0 byte: rc reads it at
 * the start, and a child is given what has changed since, in its own
 * copy of the environment (exec.c forks with RFENVG), just before exec.
 *
 * A function is there too, as the text that defines it, in a file named
 * fn# and its name. Text from /env is parsed when the function is first
 * called, not before: most of a shell's children never call it, and one
 * that isn't a function's stops the command that does, not every shell.
 * The definition is taken from the tree, never run, so nothing after it
 * in the file is either.
 */

static Var *vars;
static Fn *fns;

/* the shell's own, which a child shouldn't inherit */
static char *noexport[] = {"*", "0", "status", "apid", "pid"};

Var*
lookvar(const char *name)
{
	Var *v;

	for(v = vars; v != nil; v = v->next)
		if(strcmp(v->name, name) == 0)
			return v;
	return nil;
}

static Var*
makevar(const char *name)
{
	Var *v;

	if((v = lookvar(name)) != nil)
		return v;
	v = emalloc(sizeof *v);
	v->name = estrdup(name);
	v->next = vars;
	vars = v;
	return v;
}

static int
isnumber(const char *s)
{
	if(*s == 0)
		return 0;
	for(; *s != 0; s++)
		if(*s < '0' || *s > '9')
			return 0;
	return 1;
}

Word*
getvar(const char *name)
{
	Var *v;
	Word *w;
	int n;

	if(isnumber(name) && strcmp(name, "0") != 0){
		n = atoi(name);
		v = lookvar("*");
		for(w = v != nil ? v->val : nil; w != nil && --n > 0; w = w->next)
			;
		return w != nil ? newword(w->s, nil) : nil;
	}
	v = lookvar(name);
	return v != nil ? v->val : nil;
}

void
setvar(const char *name, Word *val)
{
	Var *v;
	Word *old;

	if(isnumber(name) && strcmp(name, "0") != 0)
		rcerror("can't set $%s", name);
	v = makevar(name);
	old = v->val;
	v->val = copywords(val);
	freewords(old);
	v->changed = 1;
}

void
setvarstr(const char *name, const char *s)
{
	setvar(name, newword(s, nil));
}

/* name=val for the length of a command: undo puts the old value back */
void
localvar(const char *name, Word *val)
{
	Var *v;

	v = makevar(name);
	pushundo(Uvar, 0, v, v->val);
	v->val = copywords(val);
	v->changed = 1;
}

static Fn*
makefn(const char *name)
{
	Fn *f;

	for(f = fns; f != nil; f = f->next)
		if(strcmp(f->name, name) == 0)
			return f;
	f = emalloc(sizeof *f);
	f->name = estrdup(name);
	f->next = fns;
	fns = f;
	return f;
}

/* the body in f's text: that must be one function's definition, f's, and nothing else */
static Node*
parsefn(Fn *f)
{
	Node *n;
	int eof;

	pushio(newio(-1, f->text, 0));
	n = parseline(&eof);
	popio();
	if(n != nil && (n = n->a) != nil && n->next == nil && n->type == Nfn && n->b != nil
	&& n->a->type == Nword && strcmp(unglob(n->a->s), f->name) == 0)
		return copytree(n->b);
	rcerror("/env/fn#%s: not that function's definition", f->name);
}

Fn*
lookfn(const char *name)
{
	Fn *f;

	for(f = fns; f != nil; f = f->next)
		if(strcmp(f->name, name) == 0)
			break;
	if(f == nil || f->text == nil)
		return nil;
	if(f->body == nil)
		f->body = parsefn(f);
	return f;
}

/*
 * A function's body is copied out of the arena. An old body is never
 * freed: the function being replaced may be the one running. One that's
 * forgotten keeps its name, for a child's /env to lose it too.
 */
void
setfn(const char *name, Node *body)
{
	Fn *f;

	f = makefn(name);
	free(f->text);
	f->text = body != nil ? estrdup(fntext(name, body)) : nil;
	f->body = copytree(body);
	f->changed = 1;
}

static int
exported(const char *name)
{
	int i;

	for(i = 0; i < (int)nelem(noexport); i++)
		if(strcmp(name, noexport[i]) == 0)
			return 0;
	return strncmp(name, "fn#", 3) != 0 && strchr(name, '/') == nil && !isnumber(name);
}

void
importenv(void)
{
	char path[256], *buf, *p, *e;
	Word *head, **tail;
	Dir *d;
	long n, i, len;
	int fd, efd, isfn;
	Var *v;
	Fn *f;

	if((fd = open("/env", OREAD)) < 0)
		return;
	n = dirread(fd, &d);
	close(fd);
	for(i = 0; i < n; i++){
		isfn = strncmp(d[i].name, "fn#", 3) == 0;
		if((!isfn && !exported(d[i].name)) || d[i].length > 1024*1024)
			continue;
		snprint(path, sizeof path, "/env/%s", d[i].name);
		if((efd = open(path, OREAD)) < 0)
			continue;
		len = d[i].length;
		buf = talloc(len + 1);
		len = read(efd, buf, len);
		close(efd);
		if(len < 0)
			continue;
		buf[len] = 0;
		if(isfn){
			f = makefn(d[i].name + 3);
			f->text = estrdup(buf);
			continue;
		}
		/* elements end with a 0; a last one without (from putenv) counts too */
		head = nil;
		tail = &head;
		for(p = buf, e = buf + len; p < e; p += strlen(p) + 1){
			*tail = newword(p, nil);
			tail = &(*tail)->next;
		}
		setvar(d[i].name, head);
		v = lookvar(d[i].name);
		v->changed = 0;
	}
	if(n > 0)
		free(d);
}

/* in a child about to exec: its copy of /env gets what has changed */
void
exportenv(void)
{
	char path[256];
	Word *w;
	Var *v;
	Fn *f;
	long n;
	int fd;

	for(f = fns; f != nil; f = f->next){
		if(!f->changed || strchr(f->name, '/') != nil || strlen(f->name) > sizeof path - 16)
			continue;
		snprint(path, sizeof path, "/env/fn#%s", f->name);
		if(f->text == nil){
			remove(path);
			continue;
		}
		if((fd = create(path, OWRITE, 0664)) < 0)
			continue;
		n = strlen(f->text);
		if(write(fd, f->text, n) != n)
			remove(path);	/* more than a variable holds: better none than half of one */
		close(fd);
	}
	for(v = vars; v != nil; v = v->next){
		if(!v->changed || !exported(v->name))
			continue;
		snprint(path, sizeof path, "/env/%s", v->name);
		if(v->val == nil){
			remove(path);
			continue;
		}
		if((fd = create(path, OWRITE, 0664)) < 0)
			continue;
		for(w = v->val; w != nil; w = w->next)
			write(fd, w->s, strlen(w->s) + 1);
		close(fd);
	}
}
