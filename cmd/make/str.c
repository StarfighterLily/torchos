/*
 * str.c: make's strings, lists of words, and patterns with a % in them.
 */
#include <u.h>
#include <libc.h>
#include "make.h"

void*
emalloc(usize n)
{
	void *p;

	if((p = mallocz(n > 0 ? n : 1, 1)) == nil)
		fatal("out of memory");
	return p;
}

void*
erealloc(void *p, usize n)
{
	if((p = realloc(p, n)) == nil)
		fatal("out of memory");
	return p;
}

char*
estrndup(char *s, long n)
{
	char *t;

	t = emalloc(n + 1);
	memmove(t, s, n);
	t[n] = 0;
	return t;
}

char*
estrdup(char *s)
{
	return estrndup(s, strlen(s));
}

void
bufn(Buf *b, char *s, long n)
{
	if(b->n + n + 1 > b->max){
		b->max = 2*b->max + n + 64;
		b->s = erealloc(b->s, b->max);
	}
	memmove(b->s + b->n, s, n);
	b->n += n;
	b->s[b->n] = 0;
}

void
bufc(Buf *b, int c)
{
	char ch;

	ch = c;
	bufn(b, &ch, 1);
}

void
bufs(Buf *b, char *s)
{
	bufn(b, s, strlen(s));
}

char*
bufstr(Buf *b)
{
	if(b->s == nil)
		bufn(b, "", 0);
	return b->s;
}

void
bufword(Buf *b, char *s, long n)
{
	if(b->n > 0 && b->s[b->n-1] != ' ')
		bufc(b, ' ');
	bufn(b, s, n);
}

void
listadd(List *l, char *s)
{
	if(l->n == l->max){
		l->max = 2*l->max + 8;
		l->w = erealloc(l->w, l->max * sizeof l->w[0]);
	}
	l->w[l->n++] = s;
}

static int
wordcmp(const void *a, const void *b)
{
	return strcmp(*(char**)a, *(char**)b);
}

void
listsort(List *l)
{
	if(l->n > 1)
		qsort(l->w, l->n, sizeof l->w[0], wordcmp);
}

void
listfree(List *l)
{
	int i;

	for(i = 0; i < l->n; i++)
		free(l->w[i]);
	free(l->w);
	*l = (List){nil, 0, 0};
}

int
blank(int c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

char*
skipblank(char *s)
{
	while(blank(*s))
		s++;
	return s;
}

char*
nextword(char **sp, long *n)
{
	char *s, *w;

	s = skipblank(*sp);
	if(*s == 0){
		*sp = s;
		return nil;
	}
	for(w = s; *s != 0 && !blank(*s); s++)
		;
	*n = s - w;
	*sp = s;
	return w;
}

void
words(List *l, char *s)
{
	char *w;
	long n;

	while((w = nextword(&s, &n)) != nil)
		listadd(l, estrndup(w, n));
}

/* does the word, of n bytes, match pat? Its % is any text that isn't empty */
int
pmatch(char *pat, char *s, long n, char **stem, long *nstem)
{
	char *pc;
	long before, after;

	if((pc = strchr(pat, '%')) == nil){
		*stem = s;
		*nstem = -1;
		return (long)strlen(pat) == n && memcmp(pat, s, n) == 0;
	}
	before = pc - pat;
	after = strlen(pc + 1);
	if(n < before + after || memcmp(s, pat, before) != 0 || memcmp(s + n - after, pc + 1, after) != 0)
		return 0;
	*stem = s + before;
	*nstem = n - before - after;
	return 1;
}

/* pat with its first % the stem */
char*
psubst(char *pat, char *stem, long nstem)
{
	Buf b;
	char *pc;

	if((pc = strchr(pat, '%')) == nil || nstem < 0)
		return estrdup(pat);
	b = (Buf){nil, 0, 0};
	bufn(&b, pat, pc - pat);
	bufn(&b, stem, nstem);
	bufs(&b, pc + 1);
	return b.s;
}
