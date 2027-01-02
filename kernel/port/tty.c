#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * The line discipline (docs/graphics.md, "The line discipline, with
 * editing"): what turns keys into lines.
 *
 * Keys are only queued when they arrive (at interrupt level). They are
 * edited and echoed by whoever reads, in ttyread: so what is typed ahead
 * of a program appears when the program reads it, after the output before
 * it, and a transcript of a session reads in order.
 *
 * The console has no cursor addressing (cons is a stream of text), so
 * editing is echoed with what every terminal has: backspace moves left,
 * printing moves right. To change the line from some rune on, go back to
 * it, print the new tail, blank what was longer, and go back to where the
 * cursor belongs. A tab's width depends on its column, so widths are worked
 * out from the column the line began in.
 *
 * There's a Tty for each terminal: the console, which the keyboard and the
 * console's serial line type at, and each other serial line (devuart.c).
 * Each has its own line, history, settings and reader to interrupt. Lantern
 * does the same for its windows, in user mode.
 */

enum {
	Nq	= 256,		/* keys typed ahead */
	Linemax	= 1024,		/* runes in a line */
	Nhist	= 500,		/* lines remembered */
	Tab	= 8,

	/* what a key did */
	Rmore	= 0,		/* nothing to read yet */
	Rline,			/* t->out has a line */
	Reof,
	Rintr,
};

struct Tty {
	void	(*write)(void*, char*, int);	/* where its echo goes */
	void	*arg;
	int	*col;		/* the column the next character goes in: whoever writes to it counts */
	int	noteid;		/* ^C goes to this note group: of the last process to open it to read */
	QLock	rl;		/* one reader at a time: there's one line */

	Lock	qlock;
	Rune	q[Nq];
	uint	qr, qw;
	Rendez	r;		/* the reader, waiting for a key */

	Rune	line[Linemax];	/* being edited */
	int	len;
	int	pos;		/* the cursor: a rune index, 0 to len */
	int	col0;		/* the column the line starts in */
	Rune	tmp[Linemax];

	char	out[Linemax*UTFmax + 1];	/* finished, for the reader to take */
	int	nout, outoff;

	Rune	*hist[Nhist];	/* line i is hist[i % Nhist], for the last Nhist of nhist */
	u16	hlen[Nhist];
	uint	nhist;
	uint	hcur;		/* the one shown; nhist is the line being typed */
	Rune	*draft;		/* the line being typed, while an older one is shown */
	int	ndraft;
	Rune	pat[Linemax];	/* Ctrl+R: what to look for, and the last place it was found */
	int	npat;
	int	searching;
	uint	shist;

	int	raw, noecho, nohist;

	/* a serial line's bytes: UTF-8 and a terminal's escape sequences */
	Rune	srune;
	int	smore;
	int	esc;
	int	escarg;
};

static void
consout(void *arg, char *s, int n)
{
	USED(arg);
	conswrite(s, n);
}

/* made here, since keys may come before there's memory to be had */
static Tty console = {.write = consout, .col = &conscol};
Tty *constty = &console;

/* a terminal whose echo goes to out(arg, s, n), which keeps *col; nil if there's no memory */
Tty*
ttyalloc(void (*out)(void*, char*, int), void *arg, int *col)
{
	Tty *t;

	t = malloc(sizeof *t);
	if(t == nil)
		return nil;
	t->write = out;
	t->arg = arg;
	t->col = col;
	return t;
}

/* what was typed and not read, forgotten: nobody was there to read it */
void
ttyflush(Tty *t)
{
	ilock(&t->qlock);
	t->qr = t->qw;
	t->smore = t->esc = 0;
	iunlock(&t->qlock);
}

/* up has it open to read: ^C is for its note group from now on */
void
ttyopen(Tty *t)
{
	if(up->noteid != 0)
		t->noteid = up->noteid;
}

/*
 * ^C and Delete (not in raw mode) also interrupt as they're typed: the
 * terminal's note group gets the note interrupt at once, whether or not
 * anyone is reading. In the queue they keep their place, and the reader
 * acts on them there, in order (dropping the line, ending the read), so a
 * session's transcript is the same however fast it was typed. One typed
 * while nobody reads is still there for the next read, which it ends.
 * The key and the note come together, under the queue's lock: a reader on
 * another CPU mustn't see the key and be off before the note is posted.
 */
void
ttyinput(Tty *t, Rune r)
{
	ilock(&t->qlock);
	if(t->qw - t->qr < Nq)
		t->q[t->qw++ % Nq] = r;
	if(!t->raw && (r == 0x03 || r == Kdel))
		if(t->noteid != 0)
			postnotepg(t->noteid, "interrupt");
	iunlock(&t->qlock);
	wakeup(&t->r);
}

/* the key an ANSI terminal means by ESC [ arg final (or ESC O final); 0 for the ones we don't know */
static Rune
csikey(Rune final, int arg)
{
	switch(final){
	case 'A':	return Kup;
	case 'B':	return Kdown;
	case 'C':	return Kright;
	case 'D':	return Kleft;
	case 'H':	return Khome;
	case 'F':	return Kend;
	case '~':
		switch(arg){
		case 1: case 7:	return Khome;
		case 4: case 8:	return Kend;
		case 2:		return Kins;
		case 3:		return Kdel;
		case 5:		return Kpgup;
		case 6:		return Kpgdown;
		}
	}
	return 0;
}

static void
serialrune(Tty *t, Rune r)
{
	switch(t->esc){
	case 1:
		if(r == '[' || r == 'O'){
			t->esc = 2;
			t->escarg = 0;
			return;
		}
		t->esc = 0;
		ttyinput(t, Kesc);
		break;
	case 2:
		if(r >= '0' && r <= '9'){
			if(t->escarg < 100)
				t->escarg = t->escarg*10 + (r - '0');
			return;
		}
		if(r == ';'){
			t->escarg = 0;
			return;
		}
		t->esc = 0;
		r = csikey(r, t->escarg);
		if(r != 0)
			ttyinput(t, r);
		return;
	}
	if(r == 0x1b){
		t->esc = 1;
		return;
	}
	/* a terminal's Enter is \r and its Backspace is DEL */
	if(r == '\r')
		r = '\n';
	else if(r == 0x7f)
		r = '\b';
	ttyinput(t, r);
}

void
ttyserial(Tty *t, uchar b)
{
	if(t->smore > 0){
		if((b & 0xc0) == 0x80){
			t->srune = t->srune << 6 | (b & 0x3f);
			if(--t->smore == 0)
				serialrune(t, t->srune);
			return;
		}
		t->smore = 0;
	}
	if(b < 0x80)
		serialrune(t, b);
	else if((b & 0xe0) == 0xc0){
		t->srune = b & 0x1f;
		t->smore = 1;
	}else if((b & 0xf0) == 0xe0){
		t->srune = b & 0x0f;
		t->smore = 2;
	}else if((b & 0xf8) == 0xf0){
		t->srune = b & 0x07;
		t->smore = 3;
	}
}

static int
havekey(void *v)
{
	Tty *t;

	t = v;
	return t->qr != t->qw;
}

/* the next key in the queue, which has one */
static Rune
takerune(Tty *t)
{
	Rune r;

	ilock(&t->qlock);
	r = t->q[t->qr++ % Nq];
	iunlock(&t->qlock);
	return r;
}

/* is a ^C (or Delete) waiting in the queue? */
static int
intrqueued(Tty *t)
{
	uint i;
	int found;

	found = 0;
	ilock(&t->qlock);
	for(i = t->qr; i != t->qw; i++)
		if(t->q[i % Nq] == 0x03 || t->q[i % Nq] == Kdel)
			found = 1;
	iunlock(&t->qlock);
	return found;
}

static Rune
getrune(Tty *t)
{
	while(!havekey(t))
		sleep(&t->r, havekey, t);
	return takerune(t);
}

static void
echo(Tty *t, Rune *r, int n)
{
	char buf[64];
	int nb;

	if(t->noecho)
		return;
	nb = 0;
	for(int i = 0; i < n; i++){
		nb += runetochar(buf + nb, r[i]);
		if(nb > (int)sizeof buf - UTFmax){
			t->write(t->arg, buf, nb);
			nb = 0;
		}
	}
	t->write(t->arg, buf, nb);
}

static void
echoc(Tty *t, char c, int n)
{
	if(t->noecho)
		return;
	while(n-- > 0)
		t->write(t->arg, &c, 1);
}

/* how many columns runes a up to b of the line take */
static int
cells(Tty *t, int a, int b)
{
	int col, cola;

	col = t->col0;
	cola = col;
	for(int i = 0; i < b; i++){
		if(i == a)
			cola = col;
		col = t->line[i] == '\t' ? (col + Tab) & ~(Tab-1) : col + 1;
	}
	return a >= b ? 0 : col - cola;
}

/* replace the line from rune `at` on with new[0..nnew), and leave the cursor at newpos */
static void
change(Tty *t, int at, Rune *new, int nnew, int newpos)
{
	int was, is;

	echoc(t, '\b', cells(t, at, t->pos));
	was = cells(t, at, t->len);
	memmove(t->line + at, new, nnew * sizeof(Rune));
	t->len = at + nnew;
	echo(t, t->line + at, nnew);
	is = cells(t, at, t->len);
	if(is < was){
		echoc(t, ' ', was - is);
		echoc(t, '\b', was - is);
	}
	echoc(t, '\b', cells(t, newpos, t->len));
	t->pos = newpos;
}

/* drop runes from..pos */
static void
erase(Tty *t, int from)
{
	int n;

	n = t->len - t->pos;
	memmove(t->tmp, t->line + t->pos, n * sizeof(Rune));
	change(t, from, t->tmp, n, from);
}

static uint
oldest(Tty *t)
{
	return t->nhist > Nhist ? t->nhist - Nhist : 0;
}

static void
histadd(Tty *t)
{
	Rune *h;
	uint i;

	if(t->len == 0 || t->nohist || t->noecho)
		return;
	i = (t->nhist - 1) % Nhist;
	if(t->nhist > 0 && t->hlen[i] == t->len && memcmp(t->hist[i], t->line, t->len * sizeof(Rune)) == 0)
		return;
	h = malloc(t->len * sizeof(Rune));
	if(h == nil)
		return;		/* no memory: the line just isn't remembered */
	memmove(h, t->line, t->len * sizeof(Rune));
	i = t->nhist % Nhist;
	free(t->hist[i]);
	t->hist[i] = h;
	t->hlen[i] = t->len;
	t->nhist++;
}

/* before an older line replaces it, keep the one being typed */
static void
savedraft(Tty *t)
{
	if(t->hcur != t->nhist)
		return;
	free(t->draft);
	t->draft = nil;
	t->ndraft = 0;
	if(t->len > 0 && (t->draft = malloc(t->len * sizeof(Rune))) != nil){
		memmove(t->draft, t->line, t->len * sizeof(Rune));
		t->ndraft = t->len;
	}
}

static void
show(Tty *t, uint i)
{
	if(i == t->nhist)
		change(t, 0, t->draft, t->ndraft, t->ndraft);
	else
		change(t, 0, t->hist[i % Nhist], t->hlen[i % Nhist], t->hlen[i % Nhist]);
	t->hcur = i;
}

static int
contains(Rune *s, int n, Rune *pat, int npat)
{
	for(int i = 0; i + npat <= n; i++)
		if(memcmp(s + i, pat, npat * sizeof(Rune)) == 0)
			return 1;
	return 0;
}

/*
 * Ctrl+R: the newest remembered line that has in it what's been typed;
 * again, the one before that. There is no search mode to learn or leave.
 */
static void
search(Tty *t)
{
	uint i;

	if(!t->searching){
		memmove(t->pat, t->line, t->len * sizeof(Rune));
		t->npat = t->len;
		t->searching = 1;
		t->shist = t->hcur;
	}
	for(i = t->shist; i-- > oldest(t); )
		if(contains(t->hist[i % Nhist], t->hlen[i % Nhist], t->pat, t->npat)){
			savedraft(t);
			t->shist = i;
			show(t, i);
			return;
		}
}

/* the line is done: hand it to the reader, and start an empty one */
static void
finish(Tty *t, int newline)
{
	t->nout = 0;
	for(int i = 0; i < t->len; i++)
		t->nout += runetochar(t->out + t->nout, t->line[i]);
	if(newline)
		t->out[t->nout++] = '\n';
	t->outoff = 0;
	t->len = t->pos = 0;
	t->hcur = t->nhist;
	free(t->draft);
	t->draft = nil;
	t->ndraft = 0;
}

static int
edit(Tty *t, Rune r)
{
	int i;

	if(r != 0x12)
		t->searching = 0;
	switch(r){
	case '\n':
		echo(t, t->line + t->pos, t->len - t->pos);
		echoc(t, '\n', 1);
		histadd(t);
		finish(t, 1);
		return Rline;
	case 0x04:		/* Ctrl+D: end of input, or the line so far with no newline */
		if(t->len == 0)
			return Reof;
		echo(t, t->line + t->pos, t->len - t->pos);
		finish(t, 0);
		return Rline;
	case 0x03:		/* Ctrl+C */
	case Kdel:
		echo(t, t->line + t->pos, t->len - t->pos);
		echoc(t, '\n', 1);
		t->len = 0;
		finish(t, 0);
		return Rintr;
	case '\b':
		if(t->pos > 0)
			erase(t, t->pos - 1);
		break;
	case 0x15:		/* Ctrl+U: the whole line, whichever side of the cursor */
		change(t, 0, t->tmp, 0, 0);
		break;
	case 0x17:		/* Ctrl+W */
		for(i = t->pos; i > 0 && (t->line[i-1] == ' ' || t->line[i-1] == '\t'); i--)
			;
		for(; i > 0 && t->line[i-1] != ' ' && t->line[i-1] != '\t'; i--)
			;
		erase(t, i);
		break;
	case 0x12:		/* Ctrl+R */
		search(t);
		break;
	case Kleft:
		if(t->pos > 0){
			echoc(t, '\b', cells(t, t->pos - 1, t->pos));
			t->pos--;
		}
		break;
	case Kright:
		if(t->pos < t->len)
			echo(t, t->line + t->pos++, 1);
		break;
	case Khome:
		echoc(t, '\b', cells(t, 0, t->pos));
		t->pos = 0;
		break;
	case Kend:
		echo(t, t->line + t->pos, t->len - t->pos);
		t->pos = t->len;
		break;
	case Kup:
		if(t->hcur > oldest(t)){
			savedraft(t);
			show(t, t->hcur - 1);
		}
		break;
	case Kdown:
		if(t->hcur < t->nhist)
			show(t, t->hcur + 1);
		break;
	default:
		/* a character goes in at the cursor; any other key does nothing */
		if((r < ' ' && r != '\t') || (r >= KF && r <= KF + 0xff) || t->len >= Linemax - 1)
			break;
		t->tmp[0] = r;
		memmove(t->tmp + 1, t->line + t->pos, (t->len - t->pos) * sizeof(Rune));
		change(t, t->pos, t->tmp, t->len - t->pos + 1, t->pos + 1);
	}
	return Rmore;
}

/* rl is held: a line, or part of one; 0 at the end of input; -1 if interrupted */
static long
readline(Tty *t, char *buf, long n)
{
	int res;

	if(t->outoff == t->nout){
		if(t->len == 0)
			t->col0 = *t->col;
		res = Rline;
		if(waserror()){
			/*
			 * A note woke the reader. ^C's own note can come before the
			 * reader sees the key: act on what was typed before the note,
			 * so a ^C there ends this read, as it would have, and not the
			 * next one. With no ^C queued, the keys stay for the next
			 * reader: a process killed while reading doesn't take them.
			 */
			res = Rmore;
			if(!t->raw && intrqueued(t))
				while(res == Rmore && havekey(t))
					res = edit(t, takerune(t));
			if(res == Rmore)
				nexterror();
		}else{
			do{
				if(t->raw){
					t->nout = runetochar(t->out, getrune(t));
					t->outoff = 0;
					break;
				}
				res = edit(t, getrune(t));
			}while(res == Rmore);
			poperror();
		}
		if(res == Reof)
			return 0;
		if(res == Rintr)
			return -1;
	}
	if(n > t->nout - t->outoff)
		n = t->nout - t->outoff;
	memmove(buf, t->out + t->outoff, n);
	t->outoff += n;
	return n;
}

long
ttyread(Tty *t, char *buf, long n)
{
	long r;

	qlock(&t->rl);
	if(waserror()){
		up->psstate = nil;
		qunlock(&t->rl);
		nexterror();
	}
	up->psstate = "Read";
	r = readline(t, buf, n);
	up->psstate = nil;
	poperror();
	qunlock(&t->rl);
	if(r < 0)
		error(Eintr);
	return r;
}

static int
setting(Tty *t, int nf, char **f)
{
	int on;

	if(nf == 1 && strcmp(f[0], "rawon") == 0)
		t->raw = 1;
	else if(nf == 1 && strcmp(f[0], "rawoff") == 0)
		t->raw = 0;
	else if(nf == 2 && ((on = strcmp(f[1], "on") == 0) || strcmp(f[1], "off") == 0)){
		if(strcmp(f[0], "echo") == 0)
			t->noecho = !on;
		else if(strcmp(f[0], "history") == 0)
			t->nohist = !on;
		else
			return -1;
	}else
		return -1;
	return 0;
}

/* a command written to a terminal's ctl file, for ctlwrite (docs/files.md, "The ctl grammar") */
void
ttyctl(void *arg, int nf, char **f, char *line)
{
	if(setting(arg, nf, f) < 0)
		errorf("unknown control message: %s", line);
}

char ttyhelp[] = "rawon\nrawoff\necho on|off\nhistory on|off\n";

/* the settings, as the commands that make them (docs/files.md, "The ctl grammar") */
int
ttyctlread(Tty *t, char *buf, int n)
{
	return snprint(buf, n, "%s\necho %s\nhistory %s\n", t->raw ? "rawon" : "rawoff",
		t->noecho ? "off" : "on", t->nohist ? "off" : "on");
}
