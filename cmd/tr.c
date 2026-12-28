#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * tr [-cs] from to, tr -d [-cs] from [to], tr -s [-c] from: characters
 * of from become those in the same places of to, or go. The characters
 * are Unicode's; a byte that isn't UTF-8 goes through as it is.
 */

typedef struct Range Range;
struct Range {
	Rune	lo;
	Rune	hi;
	uint	at;		/* the place in the set of lo */
};

typedef struct Set Set;
struct Set {
	Range	*r;
	int	n;
	uint	len;
	int	not;		/* it's every other character: -c */
};

static Biobuf in, out;

static noreturn void
usage(void)
{
	fprint(2, "usage: tr [-cs] from to\n       tr -d [-c] from\n       tr -ds [-c] from squeezed\n       tr -s [-c] from\n");
	exits("usage");
}

/* the next character of a set's description */
static char*
next(char *s, Rune *r)
{
	static char esc[] = "nntt\\\\rr--";
	int n;

	if(*s != '\\' || s[1] == 0)
		return s + chartorune(r, s);
	s++;
	if(*s >= '0' && *s <= '7'){
		*r = 0;
		for(n = 0; n < 3 && *s >= '0' && *s <= '7'; n++)
			*r = *r*8 + *s++ - '0';
		return s;
	}
	for(char *p = esc; *p != 0; p += 2)
		if(*s == *p){
			*r = *p == 'n' ? '\n' : *p == 't' ? '\t' : *p == 'r' ? '\r' : p[1];
			return s + 1;
		}
	return s + chartorune(r, s);
}

static Set
set(char *s, int not)
{
	Set t;
	Range *g;

	memset(&t, 0, sizeof t);
	t.not = not;
	/* no more ranges than bytes */
	if((t.r = malloc((strlen(s) + 1)*sizeof t.r[0])) == nil)
		sysfatal("out of memory");
	while(*s != 0){
		g = &t.r[t.n++];
		s = next(s, &g->lo);
		g->hi = g->lo;
		if(s[0] == '-' && s[1] != 0){
			s = next(s + 1, &g->hi);
			if(g->hi < g->lo)
				sysfatal("a range goes backwards");
		}
		g->at = t.len;
		t.len += g->hi - g->lo + 1;
	}
	return t;
}

/* the place of r in the set, or -1; all those of a -c set are after to's last */
static long
place(Set *t, Rune r)
{
	for(int i = 0; i < t->n; i++)
		if(t->r[i].lo <= r && r <= t->r[i].hi)
			return t->not ? -1 : (long)(t->r[i].at + r - t->r[i].lo);
	return t->not ? 0x7FFFFFFF : -1;
}

static Rune
at(Set *t, long n)
{
	Range *g;

	g = &t->r[t->n - 1];
	if((uint)n >= t->len)
		return g->hi;
	while(g->at > (uint)n)
		g--;
	return g->lo + n - g->at;
}

void
main(int argc, char *argv[])
{
	Set from, to, *squeezed;
	int cflag, dflag, sflag, raw;
	long r, last, n;

	cflag = dflag = sflag = 0;
	ARGBEGIN{
	case 'c':
		cflag = 1;
		break;
	case 'd':
		dflag = 1;
		break;
	case 's':
		sflag = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc < 1 || argc > 2 || (argc == 1 && !dflag && !sflag) || (dflag && (argc == 2) != sflag))
		usage();
	from = set(argv[0], cflag);
	memset(&to, 0, sizeof to);
	if(argc == 2){
		to = set(argv[1], 0);
		if(to.n == 0)
			sysfatal("nothing to change them to (-d takes them out)");
	}
	squeezed = !sflag ? nil : argc == 2 ? &to : &from;
	Binit(&in, 0, OREAD);
	Binit(&out, 1, OWRITE);
	last = -1;
	for(;;){
		if(in.p == in.e)
			Bflush(&out);
		if((r = Bgetrune(&in)) < 0)
			break;
		raw = r == Runeerror && in.runesize == 1;
		if(!raw && (n = place(&from, r)) >= 0){
			if(dflag)
				continue;
			if(argc == 2)
				r = at(&to, n);
		}
		if(raw){
			Bputc(&out, in.p[-1]);
			last = -1;
			continue;
		}
		if(r == last)
			continue;
		Bputrune(&out, r);
		last = squeezed != nil && place(squeezed, r) >= 0 ? r : -1;
	}
	if(in.eof < 0)
		sysfatal("error reading: %r");
	if(Bterm(&out) < 0)
		sysfatal("write error: %r");
	exits(nil);
}
