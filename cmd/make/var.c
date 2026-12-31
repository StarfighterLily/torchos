/*
 * var.c: make's variables, and text with $(...) in it expanded. A
 * variable is looked for among the automatic ones ($@ and the others, in a
 * recipe), the target's own and those of the targets that wanted it, the
 * makefiles', then in the environment.
 */
#include <u.h>
#include <libc.h>
#include "make.h"

enum {
	Nhash	= 512,
	Maxdepth = 150,		/* $( in $( in $(...: a call that calls itself for ever is found here */
};

static Var	*vars[Nhash];
static int	depth;
Pos	here;
int	autoexport;		/* export with no names: every variable */

static uint
hash(char *s, long n)
{
	uint h;

	for(h = 5381; n > 0; n--)
		h = h*33 ^ (uchar)*s++;
	return h % Nhash;
}

static Var*
lookup(char *name, long n)
{
	Var *v;

	for(v = vars[hash(name, n)]; v != nil; v = v->next)
		if((long)strlen(v->name) == n && memcmp(v->name, name, n) == 0)
			return v;
	return nil;
}

static Var*
newvar(char *name, long n)
{
	Var *v;
	uint h;

	v = emalloc(sizeof *v);
	v->name = estrndup(name, n);
	v->val = estrdup("");
	v->pos = here;
	h = hash(name, n);
	v->next = vars[h];
	vars[h] = v;
	return v;
}

/* one the makefiles haven't set is the environment's, and what isn't there either is remembered */
static Var*
getvar(char *name, long n)
{
	Var *v;
	char *e;

	if((v = lookup(name, n)) != nil)
		return v;
	v = newvar(name, n);
	if((e = osgetenv(v->name)) != nil){
		free(v->val);
		v->val = e;
		v->origin = Oenv;
		v->simple = 1;
		v->export = 1;
	}
	return v;
}

Var*
findvar(char *name, long n)
{
	Var *v;

	v = getvar(name, n);
	return v->origin == Oundef ? nil : v;
}

/* a += b, for either kind of variable */
static void
append(Var *v, char *val)
{
	Buf b;

	b = (Buf){nil, 0, 0};
	bufs(&b, v->val);
	if(b.n > 0)
		bufc(&b, ' ');
	if(v->simple){
		val = expand(val, nil);
		bufs(&b, val);
		free(val);
	}else
		bufs(&b, val);
	free(v->val);
	v->val = b.s;
}

/* op: '=', ':' for :=, '?' or '+' */
void
setvar(char *name, char *val, int op, int origin)
{
	Var *v;

	if(*name == 0)
		fatalat(here, "a variable with no name");
	if(strcmp(name, "SHELL") == 0 && origin >= Ofile){
		if(strcmp(val, "rc") == 0 || strcmp(val, "/bin/rc") == 0)
			return;
		fatalat(here, "SHELL can't be set: recipes are run by rc");
	}
	if(strcmp(name, "VPATH") == 0 && *val != 0 && origin >= Ofile)
		fatalat(here, "VPATH isn't here");
	v = getvar(name, strlen(name));
	if(v->origin > origin)
		return;
	if(op == '?'){
		if(v->origin != Oundef)
			return;
		op = '=';
	}
	v->pos = here;
	if(op == '+' && v->origin != Oundef){
		append(v, val);
		if(v->origin < origin)
			v->origin = origin;
		return;
	}
	val = op == ':' ? expand(val, nil) : estrdup(val);
	free(v->val);
	v->val = val;
	v->simple = op == ':';
	v->origin = origin;
	if(origin == Ocmd)
		v->export = 1;
}

/* a target's own variable: target: NAME = value */
void
settarget(Node *n, char *name, char *val, int op)
{
	Var *v;

	for(v = n->vars; v != nil; v = v->next)
		if(strcmp(v->name, name) == 0)
			break;
	if(op == '?'){
		if(v != nil || findvar(name, strlen(name)) != nil)
			return;
		op = '=';
	}
	if(v != nil && op == '+'){
		append(v, val);
		return;
	}
	if(v == nil){
		v = emalloc(sizeof *v);
		v->name = estrdup(name);
		v->next = n->vars;
		n->vars = v;
	}
	v->val = op == ':' ? expand(val, n) : estrdup(val);
	v->simple = op == ':';
	v->append = op == '+';
	v->origin = Ofile;
	v->pos = here;
}

Var*
pushvar(char *name)
{
	Var *v;

	v = newvar(name, strlen(name));		/* before any other of its name in the hash */
	v->origin = Olocal;
	v->simple = 1;
	return v;
}

void
popvar(Var *v)
{
	Var **l;

	for(l = &vars[hash(v->name, strlen(v->name))]; *l != v; l = &(*l)->next)
		;
	*l = v->next;
	free(v->name);
	free(v->val);
	free(v);
}

static void
value(Buf *b, Var *v, Node *scope)
{
	Pos p;

	if(v->simple){
		bufs(b, v->val);
		return;
	}
	if(v->busy)
		fatalat(v->pos, "variable %s refers to itself", v->name);
	v->busy = 1;
	p = here;
	expandto(b, v->val, strlen(v->val), scope);
	here = p;
	v->busy = 0;
}

/* the variable as the targets from n outwards have it */
static void
scoped(Buf *b, char *name, long len, Node *n, Node *scope)
{
	Var *v;

	v = getvar(name, len);
	if(v->origin < Ocmd)
		for(; n != nil; n = n->parent)
			for(Var *t = n->vars; t != nil; t = t->next){
				if((long)strlen(t->name) != len || memcmp(t->name, name, len) != 0)
					continue;
				if(t->append){
					scoped(b, name, len, n->parent, scope);
					bufc(b, ' ');
				}
				value(b, t, scope);
				return;
			}
	value(b, v, scope);
}

void
varvalue(Buf *b, char *name, long len, Node *scope)
{
	if(callarg(b, name, len) || autovar(b, name, len, scope))
		return;
	scoped(b, name, len, scope, scope);
}

/* the last character of the reference that begins at s, a $ */
char*
skipref(char *s)
{
	int open, close, n;

	open = s[1];
	if(open != '(' && open != '{')
		return open == 0 ? s : s + 1;
	close = open == '(' ? ')' : '}';
	n = 0;
	for(s++; *s != 0; s++)
		if(*s == open)
			n++;
		else if(*s == close && --n == 0)
			return s;
	fatalat(here, "$%c with no %c", open, close);
}

/* what's between $( and ): a function's call, a variable, or a variable with its words changed ($(x:.c=.o)) */
static void
reference(Buf *b, char *s, long n, Node *scope)
{
	Buf name, val;
	char *colon, *eq, *p;

	if(function(b, s, n, scope))
		return;
	name = (Buf){nil, 0, 0};
	val = (Buf){nil, 0, 0};
	expandto(&name, s, n, scope);
	bufstr(&name);
	eq = nil;
	if((colon = strchr(name.s, ':')) != nil)
		eq = strchr(colon, '=');
	if(eq != nil){
		*colon++ = 0;
		*eq++ = 0;
		varvalue(&val, name.s, strlen(name.s), scope);
		substref(b, bufstr(&val), colon, eq);
	}else{
		for(p = name.s; *p != 0; p++)
			if(blank(*p))
				fatalat(here, "there's no function %.*s here", (int)(p - name.s), name.s);
		varvalue(b, name.s, name.n, scope);
	}
	free(name.s);
	free(val.s);
}

void
expandto(Buf *b, char *s, long n, Node *scope)
{
	char *e, *t;

	if(++depth > Maxdepth)
		fatalat(here, "variables nested too deeply");
	for(e = s + n; s < e; s++){
		for(t = s; s < e && *s != '$'; s++)
			;
		bufn(b, t, s - t);
		if(s >= e)
			break;
		if(s + 1 >= e || s[1] == '$'){
			bufc(b, '$');
			s++;
			continue;
		}
		t = skipref(s);
		if(t >= e)
			fatalat(here, "$( with no )");
		if(s[1] == '(' || s[1] == '{')
			reference(b, s + 2, t - s - 2, scope);
		else
			varvalue(b, s + 1, 1, scope);
		s = t;
	}
	depth--;
}

char*
expand(char *s, Node *scope)
{
	Buf b;

	b = (Buf){nil, 0, 0};
	expandto(&b, s, strlen(s), scope);
	return bufstr(&b);
}

void
exportvar(char *name)
{
	getvar(name, strlen(name))->export = 1;
}

/* what the recipes' programs find in the environment: called once, when the makefiles have been read */
void
exportall(void)
{
	Var *v;
	char *s, *e;
	int i;

	for(i = 0; i < Nhash; i++)
		for(v = vars[i]; v != nil; v = v->next){
			if(v->origin <= Oenv || strchr(v->name, '/') != nil)
				continue;
			if(!v->export && !autoexport){
				if((e = osgetenv(v->name)) == nil)
					continue;	/* one that was there goes on being, with its new value */
				free(e);
			}
			s = v->simple ? estrdup(v->val) : expand(v->val, nil);
			osputenv(v->name, s);
			free(s);
		}
}
