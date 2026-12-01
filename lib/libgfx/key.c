#include <u.h>
#include <libc.h>
#include "gfx.h"

/*
 * The lines /dev/kbd gives (cons(3)) as keys: d or u, the key's name, and
 * for one going down the character it makes, if that's one to print. What
 * isn't, Enter and the arrows and Ctrl with a letter, is worked out here
 * from the name and the modifiers.
 */

static struct {
	char	*name;
	Rune	r;
} named[] = {
	{"enter", '\n'}, {"kpenter", '\n'}, {"backspace", '\b'}, {"tab", '\t'}, {"space", ' '}, {"esc", Kesc},
	{"home", Khome}, {"end", Kend}, {"up", Kup}, {"down", Kdown}, {"left", Kleft}, {"right", Kright},
	{"pgup", Kpgup}, {"pgdown", Kpgdown}, {"ins", Kins}, {"del", Kdel},
	/* the number pad, when it isn't giving numbers */
	{"kp7", Khome}, {"kp1", Kend}, {"kp8", Kup}, {"kp2", Kdown}, {"kp4", Kleft}, {"kp6", Kright},
	{"kp9", Kpgup}, {"kp3", Kpgdown}, {"kp0", Kins}, {"kp.", Kdel},
	{"f1", KF|1}, {"f2", KF|2}, {"f3", KF|3}, {"f4", KF|4}, {"f5", KF|5}, {"f6", KF|6},
	{"f7", KF|7}, {"f8", KF|8}, {"f9", KF|9}, {"f10", KF|10}, {"f11", KF|11}, {"f12", KF|12},
};

static int
modifier(char *s)
{
	if(strcmp(s + 1, "shift") == 0)
		return Mshift;
	if(strcmp(s + 1, "ctl") == 0)
		return Mctl;
	if(strcmp(s + 1, "alt") == 0)
		return Malt;
	if(strcmp(s + 1, "super") == 0)
		return Msuper;
	return 0;
}

int
kbdline(char *line, int *mods, Event *ev)
{
	char tmp[64], *f[4];
	int n, b, c;

	snprint(tmp, sizeof tmp, "%s", line);
	n = getfields(tmp, f, nelem(f), 1, " \n");
	memset(ev, 0, sizeof *ev);
	ev->type = Ekey;
	if(n < 2 || (f[0][0] != 'd' && f[0][0] != 'u'))
		return 0;
	ev->down = f[0][0] == 'd';
	snprint(ev->name, sizeof ev->name, "%s", f[1]);
	if((f[1][0] == 'l' || f[1][0] == 'r') && (b = modifier(f[1])) != 0){
		if(ev->down)
			*mods |= b;
		else
			*mods &= ~b;
		return 0;
	}
	if(n > 2)
		chartorune(&ev->key, f[2]);
	else
		for(int i = 0; i < (int)nelem(named); i++)
			if(strcmp(named[i].name, f[1]) == 0)
				ev->key = named[i].r;
	c = f[1][0];
	if((*mods & Mctl) && f[1][1] == 0 && ((c >= 'a' && c <= 'z') || c == '[' || c == '\\' || c == ']'))
		ev->key = c & 0x1f;
	return 1;
}
