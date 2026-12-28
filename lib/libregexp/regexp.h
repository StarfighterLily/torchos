/*
 * regexp.h: regular expressions, Plan 9's regexp(6) with UTF-8
 * (docs/userland.md, "Libraries"). A program is one allocation, freed
 * with free; it isn't changed by matching, so processes may share one.
 */

enum {
	NSUBEXP	= 32,		/* the match and its groups, at most */
};

typedef struct Resub Resub;
struct Resub {
	char	*sp;		/* nil: the group took no part */
	char	*ep;
};

typedef struct Reprog Reprog;

Reprog*	regcomp(const char*);		/* nil if it's bad, the error string saying why */
Reprog*	regcomplit(const char*);	/* every character means itself */
Reprog*	regcompnl(const char*);		/* . and [^ ] match a newline too */
Reprog*	regcompi(const char*);		/* A matches a, and a A: ASCII's letters */

/*
 * Whether the program matches anywhere in the string: 1, 0, or -1 if
 * memory ran out. The Resubs, if there are any, get the match and its
 * groups. If the first's sp isn't nil the search is from there only
 * (^ still matches where the string begins, or a line does), and if its
 * ep isn't nil it ends there, zero bytes before that being characters.
 */
int	regexec(Reprog*, const char*, Resub*, int);

/* src into dst (n bytes with its 0), & the match and \1 to \9 its groups */
void	regsub(const char *src, char *dst, int n, Resub*, int);
