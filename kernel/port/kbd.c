#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"

/*
 * The keyboard layer (docs/graphics.md, "Keyboard"). Drivers report keys
 * going down and up; this keeps the modifiers, turns a key into a rune
 * through the keymap, and gives the rune to the console's line discipline,
 * or, while #c/kbd is open, gives every event to its reader instead.
 *
 * A key's number is its scan code in the PC's set 1 (the table in the IBM
 * PC AT Technical Reference, which every PS/2 keyboard and controller
 * still speaks), plus 0x80 for the keys added later that send an 0xE0
 * prefix. Other drivers (virtio's, USB's through #c/kbdin) translate to
 * these.
 *
 * The map built in is the US one. Maps loaded through #c/kbmap come with
 * files, at N3; so do the keyboard's lights.
 */

enum {
	/* modifiers held: one bit per key, so two shifts are told apart */
	Mlshift	= 1<<0,
	Mrshift	= 1<<1,
	Mlctl	= 1<<2,
	Mrctl	= 1<<3,
	Mlalt	= 1<<4,
	Mralt	= 1<<5,
	Mlsuper	= 1<<6,
	Mrsuper	= 1<<7,
	Mshift	= Mlshift|Mrshift,
	Mctl	= Mlctl|Mrctl,

	Kcaps	= 0x3a,
	Knum	= 0x45,

	Nevent	= 64,
};

typedef struct Key Key;
struct Key {
	char	*name;
	Rune	r[2];		/* plain and shifted; for the number pad, Num Lock off and on */
	u8	mod;		/* a modifier: its bit */
	u8	pad;		/* on the number pad */
};

static Key keys[256] = {
	[0x01] = {"esc", {Kesc, Kesc}, 0, 0},
	[0x02] = {"1", {'1', '!'}, 0, 0},
	[0x03] = {"2", {'2', '@'}, 0, 0},
	[0x04] = {"3", {'3', '#'}, 0, 0},
	[0x05] = {"4", {'4', '$'}, 0, 0},
	[0x06] = {"5", {'5', '%'}, 0, 0},
	[0x07] = {"6", {'6', '^'}, 0, 0},
	[0x08] = {"7", {'7', '&'}, 0, 0},
	[0x09] = {"8", {'8', '*'}, 0, 0},
	[0x0a] = {"9", {'9', '('}, 0, 0},
	[0x0b] = {"0", {'0', ')'}, 0, 0},
	[0x0c] = {"-", {'-', '_'}, 0, 0},
	[0x0d] = {"=", {'=', '+'}, 0, 0},
	[0x0e] = {"backspace", {'\b', '\b'}, 0, 0},
	[0x0f] = {"tab", {'\t', '\t'}, 0, 0},
	[0x10] = {"q", {'q', 'Q'}, 0, 0},
	[0x11] = {"w", {'w', 'W'}, 0, 0},
	[0x12] = {"e", {'e', 'E'}, 0, 0},
	[0x13] = {"r", {'r', 'R'}, 0, 0},
	[0x14] = {"t", {'t', 'T'}, 0, 0},
	[0x15] = {"y", {'y', 'Y'}, 0, 0},
	[0x16] = {"u", {'u', 'U'}, 0, 0},
	[0x17] = {"i", {'i', 'I'}, 0, 0},
	[0x18] = {"o", {'o', 'O'}, 0, 0},
	[0x19] = {"p", {'p', 'P'}, 0, 0},
	[0x1a] = {"[", {'[', '{'}, 0, 0},
	[0x1b] = {"]", {']', '}'}, 0, 0},
	[0x1c] = {"enter", {'\n', '\n'}, 0, 0},
	[0x1d] = {"lctl", {0, 0}, Mlctl, 0},
	[0x1e] = {"a", {'a', 'A'}, 0, 0},
	[0x1f] = {"s", {'s', 'S'}, 0, 0},
	[0x20] = {"d", {'d', 'D'}, 0, 0},
	[0x21] = {"f", {'f', 'F'}, 0, 0},
	[0x22] = {"g", {'g', 'G'}, 0, 0},
	[0x23] = {"h", {'h', 'H'}, 0, 0},
	[0x24] = {"j", {'j', 'J'}, 0, 0},
	[0x25] = {"k", {'k', 'K'}, 0, 0},
	[0x26] = {"l", {'l', 'L'}, 0, 0},
	[0x27] = {";", {';', ':'}, 0, 0},
	[0x28] = {"'", {'\'', '"'}, 0, 0},
	[0x29] = {"`", {'`', '~'}, 0, 0},
	[0x2a] = {"lshift", {0, 0}, Mlshift, 0},
	[0x2b] = {"\\", {'\\', '|'}, 0, 0},
	[0x2c] = {"z", {'z', 'Z'}, 0, 0},
	[0x2d] = {"x", {'x', 'X'}, 0, 0},
	[0x2e] = {"c", {'c', 'C'}, 0, 0},
	[0x2f] = {"v", {'v', 'V'}, 0, 0},
	[0x30] = {"b", {'b', 'B'}, 0, 0},
	[0x31] = {"n", {'n', 'N'}, 0, 0},
	[0x32] = {"m", {'m', 'M'}, 0, 0},
	[0x33] = {",", {',', '<'}, 0, 0},
	[0x34] = {".", {'.', '>'}, 0, 0},
	[0x35] = {"/", {'/', '?'}, 0, 0},
	[0x36] = {"rshift", {0, 0}, Mrshift, 0},
	[0x37] = {"kp*", {'*', '*'}, 0, 0},
	[0x38] = {"lalt", {0, 0}, Mlalt, 0},
	[0x39] = {"space", {' ', ' '}, 0, 0},
	[0x3a] = {"caps", {0, 0}, 0, 0},
	[0x3b] = {"f1", {KF|1, KF|1}, 0, 0},
	[0x3c] = {"f2", {KF|2, KF|2}, 0, 0},
	[0x3d] = {"f3", {KF|3, KF|3}, 0, 0},
	[0x3e] = {"f4", {KF|4, KF|4}, 0, 0},
	[0x3f] = {"f5", {KF|5, KF|5}, 0, 0},
	[0x40] = {"f6", {KF|6, KF|6}, 0, 0},
	[0x41] = {"f7", {KF|7, KF|7}, 0, 0},
	[0x42] = {"f8", {KF|8, KF|8}, 0, 0},
	[0x43] = {"f9", {KF|9, KF|9}, 0, 0},
	[0x44] = {"f10", {KF|10, KF|10}, 0, 0},
	[0x45] = {"num", {0, 0}, 0, 0},
	[0x46] = {"scroll", {0, 0}, 0, 0},
	[0x47] = {"kp7", {Khome, '7'}, 0, 1},
	[0x48] = {"kp8", {Kup, '8'}, 0, 1},
	[0x49] = {"kp9", {Kpgup, '9'}, 0, 1},
	[0x4a] = {"kp-", {'-', '-'}, 0, 0},
	[0x4b] = {"kp4", {Kleft, '4'}, 0, 1},
	[0x4c] = {"kp5", {0, '5'}, 0, 1},
	[0x4d] = {"kp6", {Kright, '6'}, 0, 1},
	[0x4e] = {"kp+", {'+', '+'}, 0, 0},
	[0x4f] = {"kp1", {Kend, '1'}, 0, 1},
	[0x50] = {"kp2", {Kdown, '2'}, 0, 1},
	[0x51] = {"kp3", {Kpgdown, '3'}, 0, 1},
	[0x52] = {"kp0", {Kins, '0'}, 0, 1},
	[0x53] = {"kp.", {Kdel, '.'}, 0, 1},
	[0x56] = {"102", {'\\', '|'}, 0, 0},	/* the key beside left shift on keyboards with 102 keys */
	[0x57] = {"f11", {KF|11, KF|11}, 0, 0},
	[0x58] = {"f12", {KF|12, KF|12}, 0, 0},

	[0x80|0x1c] = {"kpenter", {'\n', '\n'}, 0, 0},
	[0x80|0x1d] = {"rctl", {0, 0}, Mrctl, 0},
	[0x80|0x35] = {"kp/", {'/', '/'}, 0, 0},
	[0x80|0x38] = {"ralt", {0, 0}, Mralt, 0},
	[0x80|0x47] = {"home", {Khome, Khome}, 0, 0},
	[0x80|0x48] = {"up", {Kup, Kup}, 0, 0},
	[0x80|0x49] = {"pgup", {Kpgup, Kpgup}, 0, 0},
	[0x80|0x4b] = {"left", {Kleft, Kleft}, 0, 0},
	[0x80|0x4d] = {"right", {Kright, Kright}, 0, 0},
	[0x80|0x4f] = {"end", {Kend, Kend}, 0, 0},
	[0x80|0x50] = {"down", {Kdown, Kdown}, 0, 0},
	[0x80|0x51] = {"pgdown", {Kpgdown, Kpgdown}, 0, 0},
	[0x80|0x52] = {"ins", {Kins, Kins}, 0, 0},
	[0x80|0x53] = {"del", {Kdel, Kdel}, 0, 0},
	[0x80|0x5b] = {"lsuper", {0, 0}, Mlsuper, 0},
	[0x80|0x5c] = {"rsuper", {0, 0}, Mrsuper, 0},
	[0x80|0x5d] = {"menu", {0, 0}, 0, 0},
};

typedef struct Event Event;
struct Event {
	u8	key;
	u8	down;
	Rune	r;
};

static struct {
	Lock	l;
	int	mods;
	int	caps;
	int	num;		/* Num Lock: on, as PC firmware leaves it */
	int	open;
	uchar	held[256];	/* keys now down: a held key repeats its "down", and a lock must toggle once */
	Event	ev[Nevent];
	uint	er, ew;
	Rendez	r;		/* kbdread, waiting for an event */
} kbd = {
	.num = 1,
};

static Rune
keyrune(Key *k)
{
	Rune r;
	int shift;

	shift = (kbd.mods & Mshift) != 0;
	r = k->r[k->pad ? kbd.num ^ shift : shift];
	if(kbd.caps){
		if(r >= 'a' && r <= 'z')
			r -= 'a' - 'A';
		else if(r >= 'A' && r <= 'Z')
			r += 'a' - 'A';
	}
	if((kbd.mods & Mctl) && r >= '@' && r < 0x7f)
		r &= 0x1f;
	return r;
}

/* called by keyboard drivers, at interrupt level */
void
kbdkey(int key, int down)
{
	Key *k;
	Rune r;
	int shift;

	k = &keys[key & 0xff];
	if(k->name == nil)
		return;
	ilock(&kbd.l);
	if(down)
		kbd.mods |= k->mod;
	else
		kbd.mods &= ~k->mod;
	if(down && !kbd.held[key & 0xff]){
		if(key == Kcaps)
			kbd.caps ^= 1;
		if(key == Knum)
			kbd.num ^= 1;
	}
	kbd.held[key & 0xff] = down;
	r = down ? keyrune(k) : 0;
	if(kbd.open){
		if(kbd.ew - kbd.er < Nevent)
			kbd.ev[kbd.ew++ % Nevent] = (Event){key, down, r};
		r = 0;
	}
	shift = kbd.mods & Mshift;
	iunlock(&kbd.l);
	if(kbd.open)
		wakeup(&kbd.r);
	if(r == 0)
		return;
	if(shift && (r == Kpgup || r == Kpgdown))
		consscroll(r == Kpgup ? -1 : 1);
	else
		ttyinput(constty, r);
}

/* the key called by name, n bytes of it, or -1 */
int
kbdnamed(char *name, int n)
{
	int i;

	for(i = 0; i < (int)nelem(keys); i++)
		if(keys[i].name != nil && strlen(keys[i].name) == (usize)n && strncmp(keys[i].name, name, n) == 0)
			return i;
	return -1;
}

void
kbdopen(void)
{
	ilock(&kbd.l);
	kbd.open = 1;
	kbd.er = kbd.ew;
	iunlock(&kbd.l);
}

void
kbdclose(void)
{
	ilock(&kbd.l);
	kbd.open = 0;
	iunlock(&kbd.l);
}

static int
haveevent(void *v)
{
	USED(v);
	return kbd.er != kbd.ew;
}

/*
 * The next event as a line: d or u, the key's name, and for a key going
 * down the character it makes under the modifiers now held, if it makes one.
 */
int
kbdread(char *buf, int n)
{
	char line[32];
	Event e;
	Key *k;
	int nl;

	sleep(&kbd.r, haveevent, nil);
	ilock(&kbd.l);
	e = kbd.ev[kbd.er++ % Nevent];
	iunlock(&kbd.l);
	k = &keys[e.key];
	nl = snprint(line, sizeof line - UTFmax - 2, "%c %s", e.down ? 'd' : 'u', k->name);
	if(e.r > ' ' && e.r != 0x7f && (e.r < KF || e.r > KF + 0xff)){
		line[nl++] = ' ';
		nl += runetochar(line + nl, e.r);
	}
	line[nl++] = '\n';
	if(nl > n)
		nl = n;
	memmove(buf, line, nl);
	return nl;
}
