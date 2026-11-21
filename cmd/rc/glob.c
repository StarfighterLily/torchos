#include "rc.h"

/*
 * glob.c: patterns. In a pattern, a GLOB mark before * ? or [ makes it
 * special: * any run of characters, ? any one, [a-z] one of a range,
 * [^...] (or [~...], Plan 9's) one not in it. A file name pattern is
 * matched a path element at a time; names beginning with . match only
 * if the pattern's element does too. A pattern that matches nothing is
 * left as it is, marks removed.
 */

/* the class at p (just past its [): does r match? *end gets the character after ] */
static int
class(const char *p, Rune r, const char **end)
{
	Rune lo, hi;
	int neg, ok;

	neg = 0;
	if(*p == '^' || *p == '~'){
		neg = 1;
		p++;
	}
	ok = 0;
	for(;;){
		if(*p == GLOB)
			p++;
		if(*p == 0)
			return -1;	/* no ]: not a class */
		if(*p == ']')
			break;
		p += chartorune(&lo, p);
		hi = lo;
		if(*p == '-' && p[1] != ']' && p[1] != 0){
			p++;
			if(*p == GLOB)
				p++;
			p += chartorune(&hi, p);
		}
		if(r >= lo && r <= hi)
			ok = 1;
	}
	*end = p + 1;
	return ok != neg;
}

int
match(const char *s, const char *p)
{
	const char *end;
	Rune r;
	int k;

	for(;;){
		if(*p != GLOB){
			if(*p != *s)
				return 0;
			if(*p == 0)
				return 1;
			p++;
			s++;
			continue;
		}
		p++;
		switch(*p){
		case '*':
			while(p[0] == '*' || (p[0] == GLOB && p[1] == '*'))
				p += p[0] == GLOB ? 2 : 1;
			if(*p == 0)
				return 1;
			for(;;){
				if(match(s, p))
					return 1;
				if(*s == 0)
					return 0;
				s += chartorune(&r, s);
			}
		case '?':
			if(*s == 0)
				return 0;
			s += chartorune(&r, s);
			p++;
			break;
		case '[':
			if(*s == 0)
				return 0;
			k = chartorune(&r, s);
			switch(class(p + 1, r, &end)){
			case -1:	/* an unclosed [ is itself */
				if(*s != '[')
					return 0;
				s++;
				p++;
				break;
			case 0:
				return 0;
			default:
				s += k;
				p = end;
			}
			break;
		default:	/* a mark before nothing special */
			break;
		}
	}
}

typedef struct Found Found;
struct Found {
	char	**v;
	int	n, cap;
};

static void
found(Found *f, char *s)
{
	char **nv;

	if(f->n == f->cap){
		f->cap = f->cap == 0 ? 16 : 2*f->cap;
		nv = talloc(f->cap * sizeof *nv);
		if(f->n > 0)
			memmove(nv, f->v, f->n * sizeof *nv);
		f->v = nv;
	}
	f->v[f->n++] = s;
}

static int
exists(char *name)
{
	Dir d;

	return dirstat(name, &d) == 0;
}

static int
isdir(char *name)
{
	Dir d;

	return dirstat(name, &d) == 0 && (d.mode & DMDIR) != 0;
}

static char*
join(char *dir, char *name)
{
	char *s;

	s = talloc(strlen(dir) + strlen(name) + 1);
	strcpy(s, dir);
	strcat(s, name);
	return s;
}

/* dir (empty, or ending in /) holds what matches the elements in pat, which starts at one */
static void
globdir(Found *f, char *dir, char *pat)
{
	char *slash, *elem, *rest, *name, *first;
	Dir *d;
	long n, i;
	int fd;

	slash = strchr(pat, '/');
	if(slash != nil){
		elem = talloc(slash - pat + 1);
		memmove(elem, pat, slash - pat);
		rest = slash + 1;
		while(*rest == '/')
			rest++;
	}else{
		elem = pat;
		rest = nil;
	}
	if(strchr(elem, GLOB) == nil){
		/* a plain element: no directory to read */
		name = join(dir, elem);
		if(rest == nil || *rest == 0){
			if(exists(name))
				found(f, rest != nil ? join(name, "/") : name);
			return;
		}
		globdir(f, join(name, "/"), rest);
		return;
	}
	if((fd = open(*dir != 0 ? dir : ".", OREAD)) < 0)
		return;
	n = dirread(fd, &d);
	close(fd);
	first = unglob(elem);
	for(i = 0; i < n; i++){
		if(d[i].name[0] == '.' && first[0] != '.')
			continue;
		if(!match(d[i].name, elem))
			continue;
		name = join(dir, d[i].name);
		if(rest == nil)
			found(f, name);
		else if(*rest == 0){
			if(isdir(name))
				found(f, join(name, "/"));
		}else if(isdir(name))
			globdir(f, join(name, "/"), rest);
	}
	if(n > 0)
		free(d);
}

static int
cmpstr(const void *a, const void *b)
{
	return strcmp(*(char**)a, *(char**)b);
}

Word*
glob(char *pat, Word *next)
{
	Found f;
	Word *w;
	int i;

	memset(&f, 0, sizeof f);
	if(pat[0] == '/'){
		while(pat[1] == '/')
			pat++;
		globdir(&f, "/", pat + 1);
	}else
		globdir(&f, "", pat);
	if(f.n == 0)
		return newword(unglob(pat), next);
	qsort(f.v, f.n, sizeof f.v[0], cmpstr);
	w = next;
	for(i = f.n - 1; i >= 0; i--)
		w = newword(f.v[i], w);
	return w;
}
