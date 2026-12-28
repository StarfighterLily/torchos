/*
 * retest.c: libregexp against Python's re (tools/hosttest.py makes the
 * cases and has the answers; Flare's retest). Reads cases from standard
 * input, a line each: flags, a tab, the pattern, a tab, the subject, a
 * tab, where the first match is: "-1" for none, "bad" for a pattern that
 * must not compile, or its start and end and each group's (-1 -1 for one
 * that took no part; "?" to leave the group out). The flags are letters:
 * l for regcomplit, n for regcompnl, i for regcompi, e to end the subject with ep rather
 * than a 0, and aN to search from byte N; - for none. \n, \t, \0 and \\
 * in the subject and the pattern are those bytes (\\ in a pattern is two).
 */
#include <u.h>
#include <libc.h>
#include "regexp.h"

static int cases, wrong;

static int
unescape(char *s)
{
	char *d, *s0;

	s0 = d = s;
	for(; *s != 0; s++){
		if(*s == '\\' && s[1] == 'n'){
			*d++ = '\n';
			s++;
		}else if(*s == '\\' && s[1] == '0'){
			*d++ = 0;
			s++;
		}else
			*d++ = *s;
	}
	*d = 0;
	return d - s0;
}

static void
complain(char *pat, char *subj, char *want, char *got)
{
	if(++wrong <= 20)
		printf("wrong: /%s/ on '%s': want %s, got %s\n", pat, subj, want, got);
}

static void
test(char *flags, char *pat, char *subj, char *want)
{
	Resub m[NSUBEXP];
	Reprog *p;
	char *q, *w, *end, got[2048], *copy;
	int n, r, g, bare, ok;
	long v[2];

	cases++;
	p = strchr(flags, 'l') ? regcomplit(pat) : strchr(flags, 'n') ? regcompnl(pat) :
		strchr(flags, 'i') ? regcompi(pat) : regcomp(pat);
	if(p == nil){
		if(strcmp(want, "bad") != 0)
			complain(pat, subj, want, "no program");
		return;
	}
	if(strcmp(want, "bad") == 0){
		complain(pat, subj, want, "a program");
		free(p);
		return;
	}
	/* the subject in an allocation of just its size, for ASan */
	n = unescape(subj);
	copy = malloc(n + 1);
	memcpy(copy, subj, n);
	copy[n] = 0;
	if(strchr(flags, 'e'))
		copy = realloc(copy, n + (n == 0));
	memset(m, 0, sizeof m);
	if((q = strchr(flags, 'a')) != nil)
		m[0].sp = copy + atoi(q + 1);
	if(strchr(flags, 'e'))
		m[0].ep = copy + n;
	bare = 0;
	if(m[0].sp == nil && m[0].ep == nil)
		bare = regexec(p, copy, nil, 0);
	r = regexec(p, copy, m, NSUBEXP);
	if(m[0].sp == nil || r == 0)
		snprint(got, sizeof got, "-1");
	else{
		q = got;
		for(g = 0; g < NSUBEXP && (g == 0 || m[g].sp != nil || strlen(want) > (usize)(q - got)); g++)
			q += snprint(q, got + sizeof got - q, "%s%d %d", g ? " " : "",
				m[g].sp ? (int)(m[g].sp - copy) : -1, m[g].sp ? (int)(m[g].ep - copy) : -1);
	}
	ok = 1;
	if(strcmp(want, "-1") == 0)
		ok = r == 0 && bare == 0;
	else{
		if(r != 1 || (flags[0] == '-' && bare != 1))
			ok = 0;
		w = want;
		for(g = 0; ok && *w != 0; g++){
			while(*w == ' ')
				w++;
			if(*w == '?'){
				w++;
				continue;
			}
			v[0] = strtol(w, &end, 10);
			v[1] = strtol(end, &w, 10);
			if((m[g].sp ? m[g].sp - copy : -1) != v[0] || (m[g].sp ? m[g].ep - copy : -1) != v[1])
				ok = 0;
		}
	}
	if(!ok)
		complain(pat, subj, want, got);
	free(copy);
	free(p);
}

/* regsub, which Python has nothing quite like */
static void
sub(char *pat, char *subj, char *src, int room, char *want)
{
	Resub m[10];
	Reprog *p;
	char *buf;

	cases++;
	memset(m, 0, sizeof m);
	p = regcomp(pat);
	regexec(p, subj, m, nelem(m));
	buf = malloc(room);
	regsub(src, buf, room, m, nelem(m));
	if(strcmp(buf, want) != 0)
		complain(pat, subj, want, buf);
	free(buf);
	free(p);
}

int
main(void)
{
	static char line[65536];
	char *f[4], *p;
	int i;

	while(fgets(line, sizeof line, stdin) != nil){
		if((p = strchr(line, '\n')) != nil)
			*p = 0;
		p = line;
		for(i = 0; i < 4 && p != nil; i++){
			f[i] = p;
			if((p = strchr(p, '\t')) != nil)
				*p++ = 0;
		}
		if(i != 4){
			printf("bad case: %s\n", line);
			return 2;
		}
		test(f[0], f[1], f[2], f[3]);
	}
	sub("a(b*)c", "xabbcx", "<&|\\1|\\0|\\2|\\&|\\\\>", 64, "<abbc|bb|abbc||&|\\>");
	sub("a(b*)c", "xabbcx", "<&|\\1>", 7, "<abbc|");
	sub("a(b*)c", "xabbcx", "<&|\\1>", 4, "<ab");
	sub("a(b*)c", "xabbcx", "anything", 1, "");
	sub("(x)|(y)", "y", "[\\1][\\2]\\", 64, "[][y]\\");
	printf("%d cases, %d wrong\n", cases, wrong);
	return wrong != 0;
}
