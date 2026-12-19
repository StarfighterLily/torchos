#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>
#include <gfx.h>
#include "dat.h"

/*
 * A text window's text: an array of runes. Output goes in at qh; what's
 * after it has been typed and waits to be read, so it can be edited till
 * it is, and what's before can be selected and changed too, as rio's can.
 * The line discipline is the console's (kernel/port/tty.c): the same keys,
 * with history and Ctrl+R, on the last line of what's typed.
 *
 * Lines wrap at the window's edge, a cell to a rune, or two to one whose
 * glyph is wider than the font's (Unifont's ideographs); a tab goes to the
 * next multiple of eight. What's on the screen is worked out from org each
 * time it's drawn, and only the cells that differ from what they showed
 * are drawn.
 */

enum {
	Tab	= 8,
	Ctrlc	= 0x03,
	Ctrld	= 0x04,
	Ctrlr	= 0x12,
	Ctrlu	= 0x15,
	Ctrlw	= 0x17,
};

Rune *snarf;
int nsnarf;

void
textdamage(Text *t)
{
	t->dirty = 1;
	wakepaint();
}

/* how many cells r takes */
static int
cellsof(Rune r)
{
	if(r < 0x300)
		return 1;
	return fontglyph(font, r)->w > font->width ? 2 : 1;
}

/* where rune r goes: *col, *row, but on the next row if there's no room */
static void
place(Text *t, Rune r, int *col, int *row)
{
	if(r == '\n')
		return;
	if(*col >= t->cols || (*col > 0 && r >= 0x300 && *col + cellsof(r) > t->cols)){
		*col = 0;
		++*row;
	}
}

static void
past(Text *t, Rune r, int *col, int *row)
{
	if(r == '\n'){
		*col = 0;
		++*row;
	}else if(r == '\t'){
		*col = (*col / Tab + 1) * Tab;
		if(*col > t->cols)
			*col = t->cols;
	}else
		*col += cellsof(r);
}

/* the start of the line q is on */
static int
linestart(Text *t, int q)
{
	while(q > 0 && t->r[q-1] != '\n')
		q--;
	return q;
}

/* the place n rows above the row q is on (0: the start of its row), or the text's start */
static int
backrows(Text *t, int q, int n)
{
	int s, p, col, row, want;

	for(;;){
		s = linestart(t, q);
		col = row = 0;
		for(p = s; p < q; p++){
			place(t, t->r[p], &col, &row);
			past(t, t->r[p], &col, &row);
		}
		if(q < t->nr)
			place(t, t->r[q], &col, &row);
		else if(col >= t->cols)
			row++;			/* the caret past the edge is on the next row */
		if(row >= n){
			/* on this line: where its row begins */
			want = row - n;
			col = row = 0;
			for(p = s; p < q; p++){
				place(t, t->r[p], &col, &row);
				if(row >= want)
					return p;
				past(t, t->r[p], &col, &row);
			}
			return q;
		}
		if(s == 0)
			return 0;
		n -= row + 1;
		q = s - 1;
	}
}

/* the place n rows below org, or where the last row begins */
static int
forwrows(Text *t, int q, int n)
{
	int col, row;

	col = row = 0;
	for(; q < t->nr; q++){
		place(t, t->r[q], &col, &row);
		if(row >= n)
			return q;
		past(t, t->r[q], &col, &row);
		if(t->r[q] == '\n' && row >= n)
			return q + 1 > t->nr ? t->nr : q + 1;
	}
	return backrows(t, t->nr, 0);
}

/* the row q would be on with org at the top; past the last, t->rows or more */
static int
rowof(Text *t, int q)
{
	int col, row, p;

	if(q < t->org)
		return -1;
	col = row = 0;
	for(p = t->org; p < q && row < t->rows; p++){
		place(t, t->r[p], &col, &row);
		past(t, t->r[p], &col, &row);
	}
	if(p < q)
		return t->rows;
	if(p < t->nr)
		place(t, t->r[p], &col, &row);
	else if(col >= t->cols)
		row++;
	return row;
}

/* the caret in sight: after a key */
static void
showcaret(Text *t)
{
	int row;

	if(t->q1 == t->nr){
		t->follow = 1;
		return;
	}
	row = rowof(t, t->q1);
	if(row < 0 || row >= t->rows){
		t->org = backrows(t, t->q1, t->rows / 2);
		t->follow = 0;
	}
}

/*
 * n runes in at q, every place from there on moving: the caret there too,
 * but a selection that ends there doesn't grow. 0 if there's no memory.
 */
static int
insert(Text *t, int q, Rune *r, int n)
{
	Rune *nr;
	int ar;

	if(t->nr + n > t->ar){
		ar = t->ar * 2;
		if(ar < t->nr + n + 1024)
			ar = t->nr + n + 1024;
		if((nr = realloc(t->r, ar * sizeof(Rune))) == nil)
			return 0;
		t->r = nr;
		t->ar = ar;
	}
	memmove(t->r + q + n, t->r + q, (t->nr - q) * sizeof(Rune));
	memmove(t->r + q, r, n * sizeof(Rune));
	t->nr += n;
	if(t->q1 > q || (t->q1 == q && t->q0 == q))
		t->q1 += n;
	if(t->q0 >= q && t->q0 < t->q1)
		t->q0 += n;
	else if(t->q0 >= q)
		t->q0 = t->q1;
	if(t->qh > q)
		t->qh += n;
	if(t->org > q)
		t->org += n;
	return 1;
}

static void
unshift(int *q, int q0, int q1)
{
	if(*q >= q1)
		*q -= q1 - q0;
	else if(*q > q0)
		*q = q0;
}

static void
delete(Text *t, int q0, int q1)
{
	if(q1 > t->nr)
		q1 = t->nr;
	if(q0 < 0 || q0 >= q1)
		return;
	memmove(t->r + q0, t->r + q1, (t->nr - q1) * sizeof(Rune));
	t->nr -= q1 - q0;
	unshift(&t->q0, q0, q1);
	unshift(&t->q1, q0, q1);
	unshift(&t->qh, q0, q1);
	unshift(&t->org, q0, q1);
}

/* too much of it: the oldest lines go */
static void
trim(Text *t)
{
	int n;

	if(t->nr <= Maxrunes)
		return;
	n = t->nr - Keeprunes;
	if(n > t->qh)
		n = t->qh;
	while(n < t->qh && t->r[n-1] != '\n')
		n++;
	delete(t, 0, n);
}

void
textfree(Text *t)
{
	free(t->r);
	free(t->shown);
	for(int i = 0; i < Nhist; i++)
		free(t->hist[i]);
	free(t->draft);
	free(t->pat);
	memset(t, 0, sizeof *t);
}

/* the window has a new size */
void
textsize(Window *w)
{
	Text *t;

	t = &w->t;
	t->cols = (w->w - Scroll - 2*Pad) / font->width;
	t->rows = (w->h - 2*Pad) / font->height;
	if(t->cols < 1)
		t->cols = 1;
	if(t->rows < 1)
		t->rows = 1;
	free(t->shown);
	t->shown = nil;
	if(!t->follow)
		t->org = backrows(t, t->org, 0);
	textdamage(t);
}

/*
 * Output: at qh. \b takes the rune before it away, but not the end of the
 * line above, which is as a terminal shows what programs do with it (back,
 * over it with a blank, back again). \r begins the line again: it stays as
 * it is till something else is written on it, so that a program counting
 * as it goes shows each count in the last one's place, and \r\n is a \n.
 */
static void
outrunes(Window *w, Rune *r, int n)
{
	Text *t;
	int i, j, s;

	t = &w->t;
	for(i = 0; i < n; ){
		if(r[i] == '\r'){
			t->cr = 1;
			i++;
			continue;
		}
		if(t->cr){
			t->cr = 0;
			if(r[i] != '\n'){
				s = linestart(t, t->qh);
				delete(t, s, t->qh);
			}
		}
		if(r[i] == '\b'){
			if(t->qh > 0 && t->r[t->qh-1] != '\n')
				delete(t, t->qh - 1, t->qh);
			i++;
			continue;
		}
		if(r[i] == 0 || r[i] == 0x07){
			i++;
			continue;
		}
		for(j = i+1; j < n && r[j] != '\b' && r[j] != '\r' && r[j] != 0 && r[j] != 0x07; j++)
			;
		if(!insert(t, t->qh, r + i, j - i))
			return;
		t->qh += j - i;
		i = j;
	}
}

void
textoutput(Window *w, char *s, int n)
{
	Rune r[256];
	Text *t;
	int k, nr, i;

	t = &w->t;
	nr = 0;
	while(n > 0 || (t->npart > 0 && fullrune(t->part, t->npart))){
		if(t->npart > 0){
			while(n > 0 && !fullrune(t->part, t->npart) && t->npart < UTFmax){
				t->part[t->npart++] = *s++;
				n--;
			}
			if(!fullrune(t->part, t->npart))
				break;
			k = chartorune(&r[nr++], t->part);
			for(i = k; i < t->npart; i++)
				t->part[i-k] = t->part[i];
			t->npart -= k;
		}else if((uchar)*s < Runeself){
			r[nr++] = *s++;
			n--;
		}else if(fullrune(s, n)){
			k = chartorune(&r[nr++], s);
			s += k;
			n -= k;
		}else{
			memmove(t->part, s, n);
			t->npart = n;
			n = 0;
		}
		if(nr == (int)nelem(r)){
			outrunes(w, r, nr);
			nr = 0;
		}
	}
	if(nr > 0)
		outrunes(w, r, nr);
	trim(t);
	textdamage(t);
}

char*
textutf(Text *t, long *n)
{
	char *s, *p;

	if((s = malloc((usize)t->nr * UTFmax + 1)) == nil)
		return nil;
	p = s;
	for(int i = 0; i < t->nr; i++)
		p += runetochar(p, &t->r[i]);
	*n = p - s;
	return s;
}

/*
 * What's typed and whole: up to the end of a line, or a Ctrl+D, which is
 * taken away and not read. -1 if there's none; *eof if it's the end.
 */
int
textinput(Text *t, char *buf, int n, int *eof)
{
	int e, k;

	*eof = 0;
	for(e = t->qh; e < t->nr && t->r[e] != '\n' && t->r[e] != Ctrld; e++)
		;
	if(e == t->nr)
		return -1;
	if(t->r[e] == '\n')
		e++;
	k = 0;
	while(t->qh < e && k + runelen(t->r[t->qh]) <= n)
		k += runetochar(buf + k, &t->r[t->qh++]);
	if(t->qh == e && e < t->nr && t->r[e] == Ctrld && (e == 0 || t->r[e-1] != '\n' || k == 0)){
		delete(t, e, e+1);
		*eof = k == 0;
		textdamage(t);
	}
	return k;
}

/* where the line being typed begins: after the last whole one */
static int
typed(Text *t)
{
	int q;

	for(q = t->nr; q > t->qh && t->r[q-1] != '\n' && t->r[q-1] != Ctrld; q--)
		;
	return q;
}

static void
histadd(Window *w, Rune *r, int n)
{
	Rune *h;
	Text *t;
	uint i;

	t = &w->t;
	t->hcur = t->nhist;
	if(n == 0 || w->nohist || w->noecho)
		return;
	i = (t->nhist - 1) % Nhist;
	if(t->nhist > 0 && t->hlen[i] == n && memcmp(t->hist[i], r, n * sizeof(Rune)) == 0)
		return;
	if((h = malloc(n * sizeof(Rune))) == nil)
		return;
	memmove(h, r, n * sizeof(Rune));
	i = t->nhist % Nhist;
	free(t->hist[i]);
	t->hist[i] = h;
	t->hlen[i] = n;
	t->hcur = ++t->nhist;
}

static uint
oldest(Text *t)
{
	return t->nhist > Nhist ? t->nhist - Nhist : 0;
}

/* the line being typed becomes this */
static void
setline(Text *t, Rune *r, int n)
{
	delete(t, typed(t), t->nr);
	insert(t, t->nr, r, n);
	t->q0 = t->q1 = t->nr;
}

/* before an older line replaces it, keep the one being typed */
static void
savedraft(Text *t)
{
	int q;

	if(t->hcur != t->nhist)
		return;
	q = typed(t);
	free(t->draft);
	t->ndraft = 0;
	t->draft = malloc((t->nr - q) * sizeof(Rune) + 1);
	if(t->draft != nil){
		t->ndraft = t->nr - q;
		memmove(t->draft, t->r + q, t->ndraft * sizeof(Rune));
	}
}

static void
showhist(Text *t, uint i)
{
	if(i == t->nhist)
		setline(t, t->draft, t->ndraft);
	else
		setline(t, t->hist[i % Nhist], t->hlen[i % Nhist]);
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

static void
search(Text *t)
{
	uint i;
	int q;

	if(!t->searching){
		q = typed(t);
		free(t->pat);
		t->npat = t->nr - q;
		if((t->pat = malloc(t->npat * sizeof(Rune) + 1)) == nil)
			return;
		memmove(t->pat, t->r + q, t->npat * sizeof(Rune));
		t->searching = 1;
		t->shist = t->hcur;
	}
	for(i = t->shist; i-- > oldest(t); )
		if(contains(t->hist[i % Nhist], t->hlen[i % Nhist], t->pat, t->npat)){
			savedraft(t);
			t->shist = i;
			showhist(t, i);
			return;
		}
}

static void
cutsel(Text *t)
{
	delete(t, t->q0, t->q1);
	t->q1 = t->q0;
}

/* typed at the caret: in place of what's selected */
static void
type(Window *w, Rune r)
{
	Text *t;

	t = &w->t;
	cutsel(t);
	if(t->q0 >= t->qh && t->nr - t->qh >= Maxtyped)
		return;
	insert(t, t->q0, &r, 1);	/* at qh itself it's typed, not output: qh stays where it was */
}

/* Ctrl+C or Delete: what's typed goes, and whoever is reading is told so */
static void
interrupt(Window *w)
{
	Text *t;
	Rune nl;

	t = &w->t;
	w->nsecret = 0;
	w->nraw = 0;
	if(w->consr.first != nil){
		/* what was typed stays, above */
		nl = '\n';
		insert(t, t->nr, &nl, 1);
		t->qh = t->nr;
	}else
		delete(t, t->qh, t->nr);
	t->q0 = t->q1 = t->nr;
	t->hcur = t->nhist;
	wininterrupt(w);
	replyerr(&w->consr, "interrupted");
}

/* the line typed unechoed, finished */
static void
secretdone(Window *w, int newline)
{
	for(int i = 0; i < w->nsecret && w->nraw < Nraw; i++)
		w->rawq[w->nraw++] = w->secret[i];
	if(newline && w->nraw < Nraw)
		w->rawq[w->nraw++] = '\n';
	w->nsecret = 0;
}

static void
secretkey(Window *w, Rune r)
{
	switch(r){
	case '\n':
		secretdone(w, 1);
		break;
	case Ctrld:
		secretdone(w, 0);
		break;
	case '\b':
		if(w->nsecret > 0)
			w->nsecret--;
		break;
	case Ctrlu:
		w->nsecret = 0;
		break;
	default:
		if((r >= ' ' || r == '\t') && (r < KF || r > KF+0xff) && w->nsecret < Nraw - 2)
			w->secret[w->nsecret++] = r;
	}
}

static int
wordstart(Text *t, int q, int from)
{
	while(q > from && (t->r[q-1] == ' ' || t->r[q-1] == '\t'))
		q--;
	while(q > from && t->r[q-1] != ' ' && t->r[q-1] != '\t' && t->r[q-1] != '\n')
		q--;
	return q;
}

static void
edit(Window *w, Rune r)
{
	Text *t;
	int from, old;

	t = &w->t;
	if(r != Ctrlr)
		t->searching = 0;
	/* the caret in what's been read or written before: it's only text there */
	old = t->q0 < t->qh;
	from = old ? linestart(t, t->q0) : typed(t);
	if(!old && t->q0 < from)
		from = t->qh;
	switch(r){
	case '\n':
		if(old){
			type(w, r);
			break;
		}
		from = typed(t);
		histadd(w, t->r + from, t->nr - from);
		t->q0 = t->q1 = t->nr;
		type(w, '\n');
		break;
	case Ctrld:
		t->q0 = t->q1 = t->nr;
		type(w, Ctrld);
		break;
	case '\b':
		if(t->q0 != t->q1)
			cutsel(t);
		else if(t->q0 > 0 && t->q0 != t->qh)
			delete(t, t->q0 - 1, t->q0);
		break;
	case Ctrlu:
		if(old)
			delete(t, from, t->q0);
		else
			setline(t, nil, 0);
		break;
	case Ctrlw:
		delete(t, wordstart(t, t->q0, from), t->q0);
		break;
	case Ctrlr:
		search(t);
		break;
	case Kleft:
		if(t->q0 > 0)
			t->q0--;
		t->q1 = t->q0;
		break;
	case Kright:
		if(t->q1 < t->nr)
			t->q1++;
		t->q0 = t->q1;
		break;
	case Khome:
		t->q0 = t->q1 = from;
		break;
	case Kend:
		while(old && t->q0 < t->nr && t->r[t->q0] != '\n')
			t->q0++;
		if(!old)
			t->q0 = t->nr;
		t->q1 = t->q0;
		break;
	case Kup:
		if(t->hcur > oldest(t)){
			savedraft(t);
			showhist(t, t->hcur - 1);
		}
		break;
	case Kdown:
		if(t->hcur < t->nhist)
			showhist(t, t->hcur + 1);
		break;
	default:
		if((r < ' ' && r != '\t') || (r >= KF && r <= KF + 0xff))
			return;
		type(w, r);
	}
	showcaret(t);
}

void
textkey(Window *w, Rune r, int shifted)
{
	Text *t;

	t = &w->t;
	if(r == 0)
		return;
	if((r == Kpgup || r == Kpgdown) && (shifted || !w->raw)){
		textscroll(w, r == Kpgup ? -t->rows/2 : t->rows/2);
		return;
	}
	if(w->raw){
		if(w->nraw < Nraw)
			w->rawq[w->nraw++] = r;
	}else if(r == Ctrlc || r == Kdel)
		interrupt(w);
	else if(w->noecho)
		secretkey(w, r);
	else
		edit(w, r);
	textdamage(t);
	consread(w);
}

/*
 * The mouse, and the menu.
 */

int
textat(Window *w, int x, int y)
{
	Text *t;
	int col, row, c, r, q;

	t = &w->t;
	x -= Scroll + Pad;
	y -= Pad;
	c = x < 0 ? 0 : (x + font->width/2) / font->width;
	r = y < 0 ? 0 : y / font->height;
	if(y < 0)
		c = 0;
	col = row = 0;
	for(q = t->org; q < t->nr; q++){
		place(t, t->r[q], &col, &row);
		if(row > r)
			return q;
		if(row == r && (col >= c || t->r[q] == '\n'))
			return q;
		if(row == r && t->r[q] == '\t' && c < (col / Tab + 1) * Tab)
			return q;
		if(row == r && c < col + cellsof(t->r[q]))
			return q;
		past(t, t->r[q], &col, &row);
	}
	return t->nr;
}

void
textselect(Window *w, int q0, int q1)
{
	Text *t;

	t = &w->t;
	t->q0 = q0 < q1 ? q0 : q1;
	t->q1 = q0 < q1 ? q1 : q0;
	textdamage(t);
}

static int
wordrune(Rune r)
{
	return (r >= 'a' && r <= 'z') || (r >= 'A' && r <= 'Z') || (r >= '0' && r <= '9') || r == '_' || r >= 0xa0;
}

/* a double click: the word, or at the start or end of a line the line */
void
textword(Window *w, int q)
{
	Text *t;
	int a, b;

	t = &w->t;
	a = b = q;
	if(q == t->nr || t->r[q] == '\n' || q == 0 || t->r[q-1] == '\n'){
		a = linestart(t, q);
		while(b < t->nr && t->r[b] != '\n')
			b++;
		if(b < t->nr)
			b++;
	}else{
		while(a > 0 && wordrune(t->r[a-1]))
			a--;
		while(b < t->nr && wordrune(t->r[b]))
			b++;
	}
	textselect(w, a, b);
}

/* rows forward, or back if it's negative */
void
textscroll(Window *w, int n)
{
	Text *t;
	int end;

	t = &w->t;
	end = backrows(t, t->nr, t->rows - 1);
	if(t->follow)
		t->org = end;
	t->org = n < 0 ? backrows(t, t->org, -n) : forwrows(t, t->org, n);
	t->follow = t->org >= end;
	textdamage(t);
}

void
textscrollto(Window *w, int part, int whole)
{
	Text *t;
	int q;

	t = &w->t;
	if(whole <= 0 || part < 0)
		part = 0;
	else if(part > whole)
		part = whole;
	q = whole > 0 ? (int)((vlong)t->nr * part / whole) : 0;
	t->org = backrows(t, q, 0);
	t->follow = t->org >= backrows(t, t->nr, t->rows - 1);
	textdamage(t);
}

int
setsnarf(Rune *r, int n)
{
	Rune *s;

	if(n > Maxsnarf || (s = malloc(n * sizeof(Rune) + 1)) == nil)
		return -1;
	memmove(s, r, n * sizeof(Rune));
	free(snarf);
	snarf = s;
	nsnarf = n;
	return 0;
}

void
textsnarf(Window *w)
{
	Text *t;

	t = &w->t;
	if(t->q1 > t->q0)
		setsnarf(t->r + t->q0, t->q1 - t->q0);
}

void
textcut(Window *w)
{
	textsnarf(w);
	cutsel(&w->t);
	textdamage(&w->t);
}

void
textpaste(Window *w)
{
	Text *t;
	int q;

	t = &w->t;
	cutsel(t);
	q = t->q0;
	if(nsnarf == 0 || (q >= t->qh && t->nr - t->qh + nsnarf > Maxtyped))
		return;
	if(insert(t, q, snarf, nsnarf)){
		t->q0 = q;
		t->q1 = q + nsnarf;
	}
	textdamage(t);
	consread(w);
}

/* what's selected, or the snarf buffer, typed at the end, and Enter */
void
textsend(Window *w)
{
	Text *t;
	Rune nl;

	t = &w->t;
	if(t->q1 > t->q0)
		textsnarf(w);
	if(nsnarf == 0 || t->nr - t->qh + nsnarf + 1 > Maxtyped || !insert(t, t->nr, snarf, nsnarf))
		return;
	nl = '\n';
	if(snarf[nsnarf-1] != '\n'){
		histadd(w, snarf, nsnarf);
		insert(t, t->nr, &nl, 1);
	}
	t->q0 = t->q1 = t->nr;
	t->follow = 1;
	textdamage(t);
	consread(w);
}

/*
 * Drawing: the cells there should be, and those that differ drawn.
 */

static void
scrollbar(Window *w)
{
	Text *t;
	Rect r;
	int end, n, a, b, col, row;

	t = &w->t;
	/* what's in sight, as a part of the text */
	col = row = 0;
	for(end = t->org; end < t->nr && row < t->rows; end++){
		place(t, t->r[end], &col, &row);
		if(row >= t->rows)
			break;
		past(t, t->r[end], &col, &row);
	}
	n = t->nr > 0 ? t->nr : 1;
	a = (vlong)w->h * t->org / n;
	b = t->nr > 0 ? (int)((vlong)w->h * end / n) : w->h;
	if(b < a + 4)
		b = a + 4;
	if(a == t->thumb0 && b == t->thumb1 && t->shown != nil)
		return;
	t->thumb0 = a;
	t->thumb1 = b;
	r = rect(0, 0, Scroll, w->h);
	imgfill(w->img, r, Cbar);
	imgfill(w->img, rect(2*scale, a, Scroll - 2*scale, b), Cthumb);
	if(!w->hidden)
		damage(rectat(inside(w).x0, inside(w).y0, Scroll, w->h));
}

static void
drawcell(Window *w, int col, int row, u32 v)
{
	u32 fg, bg;
	Rune r;
	int x, y;

	r = v & Crune;
	if(r == Ccovered)
		return;
	fg = Cfg;
	bg = v & Csel ? Cselbg : Cbg;
	if(v & Ccaret){
		fg = Cbg;
		bg = Cfg;
	}
	x = Scroll + Pad + col * font->width;
	y = Pad + row * font->height;
	imgcell(w->img, x, y, font, r, fg, bg);
	if(v & Cdim)
		imgborder(w->img, rectat(x, y, cellsof(r) * font->width, font->height), 1, Cother);
}

void
textdraw(Window *w)
{
	Text *t;
	Rune r;
	Rect d, in;
	u32 *cell, v;
	int n, col, row, c, x0, y0, x1, y1, caret, all;

	t = &w->t;
	t->dirty = 0;
	if(w->img == nil || w->graphic)
		return;
	if(t->follow)
		t->org = backrows(t, t->nr, t->rows - 1);
	n = t->cols * t->rows;
	if((cell = malloc(n * sizeof *cell)) == nil)
		return;
	for(int i = 0; i < n; i++)
		cell[i] = ' ';
	caret = w == current ? Ccaret : Cdim;
	col = row = 0;
	for(int q = t->org; q <= t->nr; q++){
		r = q < t->nr ? t->r[q] : '\n';
		place(t, r, &col, &row);
		if(row >= t->rows)
			break;
		v = 0;
		if(q >= t->q0 && q < t->q1)
			v = Csel;
		c = col < t->cols ? col : t->cols - 1;
		if(t->q0 == t->q1 && q == t->q0){
			if(q == t->nr && col >= t->cols){
				/* past the edge: at the start of the next row, if it's in sight */
				if(row + 1 < t->rows)
					cell[(row+1) * t->cols] |= caret;
			}else
				v |= caret;
		}
		if(q == t->nr)
			r = ' ';
		if(r == '\n'){
			if(col < t->cols){
				cell[row * t->cols + c] = ' ' | v;
				for(int i = c+1; v & Csel && i < t->cols; i++)
					cell[row * t->cols + i] = ' ' | Csel;
			}
		}else if(r == '\t'){
			x1 = (col / Tab + 1) * Tab;
			for(int i = col; i < x1 && i < t->cols; i++)
				cell[row * t->cols + i] = ' ' | (i == col ? v : v & Csel);
		}else if(col < t->cols && (q < t->nr || v != 0)){
			cell[row * t->cols + c] = (r < ' ' ? Runeerror : r) | v;
			if(c + 1 < t->cols && cellsof(r) > 1)
				cell[row * t->cols + c + 1] = Ccovered | v;
		}
		if(q < t->nr)
			past(t, r, &col, &row);
	}
	in = inside(w);
	all = t->shown == nil;
	if(all){
		imgfill(w->img, imgrect(w->img), Cbg);
		damage(in);
	}
	scrollbar(w);
	x0 = t->cols;
	y0 = t->rows;
	x1 = y1 = 0;
	for(int i = 0; i < n; i++)
		if(all || cell[i] != t->shown[i]){
			col = i % t->cols;
			row = i / t->cols;
			if(!all || cell[i] != ' ')
				drawcell(w, col, row, cell[i]);
			if(col < x0)
				x0 = col;
			if(col >= x1)
				x1 = col + 1;
			if(x1 < t->cols && col + 1 == x1 && (cell[i] & Crune) != Ccovered && (cell[i+1] & Crune) == Ccovered)
				x1++;		/* its other half */
			if(row < y0)
				y0 = row;
			y1 = row + 1;
		}
	free(t->shown);
	t->shown = cell;
	if(x0 < x1 && !all && !w->hidden){
		d = rect(Scroll + Pad + x0 * font->width, Pad + y0 * font->height, Scroll + Pad + x1 * font->width, Pad + y1 * font->height);
		damage(rect(in.x0 + d.x0, in.y0 + d.y0, in.x0 + d.x1, in.y0 + d.y1));
	}
}
