/*
 * locale.c: C's locale and C.UTF-8, which differ in nothing here: text is
 * UTF-8 to the multibyte functions either way (stdlib.c). Any other name
 * is refused, so a program falls back as it would on a system without it.
 */
#include <locale.h>
#include <string.h>

static char	*name = "C";

char*
setlocale(int cat, const char *l)
{
	size_t n;

	if(cat < 0 || cat > LC_ALL)
		return NULL;
	if(l == NULL)
		return name;
	n = strlen(l);
	if(*l == 0 || strcmp(l, "C.UTF-8") == 0 || (n > 5 && (strcmp(l + n - 5, "UTF-8") == 0 || strcmp(l + n - 4, "utf8") == 0)))
		name = "C.UTF-8";
	else if(strcmp(l, "C") == 0 || strcmp(l, "POSIX") == 0)
		name = "C";
	else
		return NULL;
	return name;
}

struct lconv*
localeconv(void)
{
	static struct lconv c = {
		".", "", "", "", "", "", "", "", "", "",
		127, 127, 127, 127, 127, 127, 127, 127,
	};

	return &c;
}
