#include <u.h>
#include <libc.h>
#include "regexp.h"

/* what replaces a match: as much of it as there's room for */

static char*
put(char *d, char *e, const char *s, int n)
{
	if(n > e - d)
		n = e - d;
	memmove(d, s, n);
	return d + n;
}

void
regsub(const char *src, char *dst, int n, Resub *mp, int ms)
{
	char *d, *e;
	int g;

	if(n <= 0)
		return;
	d = dst;
	e = dst + n - 1;
	for(; *src != 0; src++){
		g = -1;
		if(*src == '&')
			g = 0;
		else if(*src == '\\' && src[1] >= '0' && src[1] <= '9')
			g = *++src - '0';
		else if(*src == '\\' && src[1] != 0)
			src++;
		if(g < 0)
			d = put(d, e, src, 1);
		else if(g < ms && mp[g].sp != nil)
			d = put(d, e, mp[g].sp, mp[g].ep - mp[g].sp);
	}
	*d = 0;
}
