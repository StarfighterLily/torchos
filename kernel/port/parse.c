#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * The ctl grammar (docs/files.md, "The ctl grammar"), for every control
 * file. A write is commands, a line each, applied in order until one
 * fails, whose error fails the write. A command's words are separated by
 * blanks and quoted as rc quotes them: 'a b' is one word, '' within quotes
 * a quote. A line starting # is a comment, so that all a ctl file reads
 * can be written back. help, alone on a line, makes the file's next read
 * give the commands it takes instead of its state (ctlread).
 */

enum {
	Ctlmax	= 1024,		/* a write to a control file */
	Nhelp	= 8,		/* files asked for help and not yet read */
	Nfields	= 16,		/* words in a command */
};

/*
 * The files asked for help, by device, tree and qid: their next read, by
 * any process, gives the help, until it reaches the end. Asking when the
 * table is full forgets the oldest.
 */
static struct {
	Lock	l;
	struct {
		int	type;
		u32	dev;
		u64	path;
	} f[Nhelp];
	int	n;		/* in f */
} helps;

/* split s into words, in place: how many (nf+1 if more than nf); error if a quote isn't closed */
int
tokenize(char *s, char **f, int nf)
{
	char *w;
	int n;

	n = 0;
	for(;;){
		while(*s == ' ' || *s == '\t')
			s++;
		if(*s == 0)
			return n;
		if(n == nf)
			return nf + 1;
		f[n++] = w = s;
		while(*s != 0 && *s != ' ' && *s != '\t'){
			if(*s != '\''){
				*w++ = *s++;
				continue;
			}
			for(s++;; s++){
				if(*s == 0)
					error("unbalanced quote");
				if(*s == '\''){
					if(s[1] != '\'')
						break;
					s++;	/* '' inside: one quote */
				}
				*w++ = *s;
			}
			s++;		/* the closing quote */
		}
		if(*s != 0)
			s++;		/* the blank that ended it: w is at or before it */
		*w = 0;
	}
}

static int
helpfind(Chan *c)
{
	for(int i = 0; i < helps.n; i++)
		if(helps.f[i].type == c->type && helps.f[i].dev == c->dev && helps.f[i].path == c->qid.path)
			return i;
	return -1;
}

static void
helpask(Chan *c)
{
	ilock(&helps.l);
	if(helpfind(c) < 0){
		if(helps.n == Nhelp){
			memmove(&helps.f[0], &helps.f[1], (Nhelp-1) * sizeof helps.f[0]);
			helps.n--;
		}
		helps.f[helps.n].type = c->type;
		helps.f[helps.n].dev = c->dev;
		helps.f[helps.n].path = c->qid.path;
		helps.n++;
	}
	iunlock(&helps.l);
}

/* is c's help due? done: it has been read to the end, so forget the asking */
static int
helpdue(Chan *c, int done)
{
	int i;

	ilock(&helps.l);
	i = helpfind(c);
	if(i >= 0 && done){
		memmove(&helps.f[i], &helps.f[i+1], (helps.n - i - 1) * sizeof helps.f[0]);
		helps.n--;
	}
	iunlock(&helps.l);
	return i >= 0;
}

/*
 * A write of n bytes at buf to the control file c: each command, but
 * help, given to fn with its words, and line as written for an error
 * message. fn raises an error to refuse one, which stops the rest.
 */
void
ctlwrite(Chan *c, void *buf, long n, void (*fn)(void *arg, int nf, char **f, char *line), void *arg)
{
	char *tmp, *copy, *p, *e, *f[Nfields];
	int nf, k;

	if(n >= Ctlmax)
		error(Etoobig);
	tmp = malloc(2*Ctlmax);
	if(tmp == nil)
		error(Enomem);
	copy = tmp + Ctlmax;
	if(waserror()){
		free(tmp);
		nexterror();
	}
	memmove(tmp, buf, n);
	tmp[n] = 0;
	for(p = tmp; *p != 0; p = e){
		e = strchr(p, '\n');
		if(e != nil)
			*e++ = 0;
		else
			e = p + strlen(p);
		k = strlen(p);
		if(k > 0 && p[k-1] == '\r')
			p[k-1] = 0;
		while(*p == ' ' || *p == '\t')
			p++;
		if(*p == 0 || *p == '#')
			continue;
		kstrcpy(copy, p, Ctlmax);
		nf = tokenize(p, f, nelem(f));
		if(nf > (int)nelem(f))
			errorf("too many words: %s", copy);
		if(nf == 1 && strcmp(f[0], "help") == 0)
			helpask(c);
		else
			fn(arg, nf, f, copy);
	}
	poperror();
	free(tmp);
}

/* a read of the control file c: its state, as commands; or its help, if asked for */
long
ctlread(Chan *c, void *buf, long n, vlong off, char *state, char *help)
{
	long r;

	if(helpdue(c, 0)){
		r = readstr(off, buf, n, help);
		if(r == 0)
			helpdue(c, 1);
		return r;
	}
	return readstr(off, buf, n, state);
}
