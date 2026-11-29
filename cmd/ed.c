#include <u.h>
#include <libc.h>
#include <bio.h>
#include <regexp.h>

/*
 * ed [-] [-p prompt] [file]: the line editor, as Unix has it and as Torch
 * on Flare had it, with regexp(6)'s expressions. Lines are addressed by
 * number, . (the current line), $ (the last), /re/ and ?re? (the next or
 * last line matching) and 'x (a line marked with k), each with +n or -n
 * after; two make a range. ed(1) has the commands.
 *
 * The text is an array of lines, each a block of its own that's never
 * changed but replaced, so a copy of a line, or of all of them to undo a
 * command with, is a pointer to it and a count of who holds it.
 */

typedef struct Line Line;
struct Line {
	long	ref;
	long	len;		/* without the newline, which isn't kept */
	char	s[];
};

typedef struct Ent Ent;
struct Ent {
	Line	*l;
	int	flag;		/* g has yet to come to it */
};

typedef struct Text Text;
struct Text {
	Ent	*e;		/* e[1] to e[n]; e[0] isn't a line */
	long	n;
	long	cap;
	long	dot;
};

/* bytes that grow: kept from one use to the next, so an error leaks nothing */
typedef struct Buf Buf;
struct Buf {
	char	*s;
	long	n;
	long	cap;
};

static Biobuf out;
static Text text, undone;
static int canundo, snapped, ingl;
static long wasdot;	/* the current line when the command began */
static long gcur;		/* in g: every line before it is done with */
static long marks[26];
static int modified, warned, explain, prompting, quiet;
static char *prompt = "*";
static char *fname;
static char errmsg[ERRMAX+64];
static Buf cmd, gcmd, re, rep, newline, gtext;
static char *cp;		/* where the command is being read */
static char *gp;		/* in g, where the rest of its commands are */
static long a1, a2;
static int na;			/* addresses given */
static Reprog *prog;
static Resub sub[10];
static jmp_buf top;
static volatile int intr;

static void	command(void);

static noreturn void __attribute__((format(printf, 1, 2)))
error(char *fmt, ...)
{
	va_list arg;

	va_start(arg, fmt);
	vsnprint(errmsg, sizeof errmsg, fmt, arg);
	va_end(arg);
	longjmp(top, 1);
}

static void
check(void)
{
	if(intr)
		error("interrupted");
}

static void
note(void *ureg, char *msg)
{
	USED(ureg);
	if(strcmp(msg, "interrupt") == 0){
		intr = 1;
		noted(NCONT);
	}
	noted(NDFLT);
}

static void
room(Buf *b, long n)
{
	char *s;
	long cap;

	if(n <= b->cap)
		return;
	cap = n + n/2 + 128;
	if((s = realloc(b->s, cap)) == nil)
		error("out of memory");
	b->s = s;
	b->cap = cap;
}

static void
addn(Buf *b, char *s, long n)
{
	room(b, b->n + n);
	memmove(b->s + b->n, s, n);
	b->n += n;
}

static void
addc(Buf *b, int c)
{
	char ch;

	ch = c;
	addn(b, &ch, 1);
}

/*
 * Input: from what's typed, or in g from its commands.
 */

static char ibuf[8192];
static long ipos, ilen;

/* the next line, added to b without its newline, and a 0 after: 0 at the end */
static int
getline(Buf *b)
{
	char *nl;
	long had, n;

	had = b->n;
	if(ingl){
		if(*gp == 0)
			return 0;
		nl = strchr(gp, '\n');
		n = nl != nil ? nl - gp : (long)strlen(gp);
		addn(b, gp, n);
		gp += n + (nl != nil);
	}else
		for(;;){
			if(ipos == ilen){
				Bflush(&out);
				n = read(0, ibuf, sizeof ibuf);
				check();
				if(n <= 0){
					if(b->n == had)
						return 0;
					break;
				}
				ipos = 0;
				ilen = n;
			}
			nl = memchr(ibuf + ipos, '\n', ilen - ipos);
			n = (nl != nil ? nl - ibuf : ilen) - ipos;
			addn(b, ibuf + ipos, n);
			ipos += n + (nl != nil);
			if(nl != nil)
				break;
		}
	addc(b, 0);
	b->n--;
	return 1;
}

/* the command goes on in another line, the \ before this one's end kept */
static void
more(void)
{
	long at;

	at = cp - cmd.s;
	addc(&cmd, '\n');
	if(!getline(&cmd)){
		addc(&cmd, 0);
		cmd.n--;
	}
	cp = cmd.s + at;
}

/*
 * The lines.
 */

static Line*
mkline(char *s, long n)
{
	Line *l;

	if((l = malloc(sizeof *l + n)) == nil)
		error("out of memory");
	l->ref = 1;
	l->len = n;
	memmove(l->s, s, n);
	return l;
}

static void
drop(Line *l)
{
	if(--l->ref == 0)
		free(l);
}

/* room for n lines in t; with none, t as it was and 0 */
static int
grow(Text *t, long n)
{
	Ent *e;
	long cap;

	if(n < t->cap)
		return 1;
	cap = n + n/4 + 64;
	if((e = realloc(t->e, cap*sizeof e[0])) == nil)
		return 0;
	t->e = e;
	t->cap = cap;
	return 1;
}

static void
clear(Text *t)
{
	for(long i = 1; i <= t->n; i++)
		drop(t->e[i].l);
	t->n = t->dot = 0;
}

/* before the first change a command makes: the text as it is, for u; with no memory for it, nothing */
static void
changing(void)
{
	modified = 1;
	if(snapped)
		return;
	snapped = 1;
	canundo = 0;
	clear(&undone);
	if(!grow(&undone, text.n))
		return;
	for(long i = 1; i <= text.n; i++){
		undone.e[i].l = text.e[i].l;
		undone.e[i].flag = 0;
		undone.e[i].l->ref++;
	}
	undone.n = text.n;
	undone.dot = wasdot;
	canundo = 1;
}

/* the n lines in e, each a reference of the text's now, after line k */
static void
insert(long k, Ent *e, long n)
{
	if(n == 0)
		return;
	changing();
	if(!grow(&text, text.n + n)){
		for(long i = 0; i < n; i++)
			drop(e[i].l);
		error("out of memory");
	}
	memmove(&text.e[k+1+n], &text.e[k+1], (text.n - k)*sizeof text.e[0]);
	memmove(&text.e[k+1], e, n*sizeof e[0]);
	text.n += n;
	for(int i = 0; i < 26; i++)
		if(marks[i] > k)
			marks[i] += n;
	if(gcur > k)
		gcur += n;
}

static void
insert1(long k, char *s, long n)
{
	Ent e;

	e.l = mkline(s, n);
	e.flag = 0;
	insert(k, &e, 1);
}

static void
delete(long a, long b)
{
	long n;

	changing();
	n = b - a + 1;
	for(long i = a; i <= b; i++)
		drop(text.e[i].l);
	memmove(&text.e[a], &text.e[b+1], (text.n - b)*sizeof text.e[0]);
	text.n -= n;
	for(int i = 0; i < 26; i++){
		if(marks[i] > b)
			marks[i] -= n;
		else if(marks[i] >= a)
			marks[i] = 0;
	}
	if(gcur > b)
		gcur -= n;
	else if(gcur > a)
		gcur = a;
}

static void
replace(long i, char *s, long n)
{
	Line *l;

	l = mkline(s, n);
	changing();
	drop(text.e[i].l);
	text.e[i].l = l;
}

static void
undo(void)
{
	Text t;

	if(!canundo)
		error("nothing to undo");
	t = text;
	text = undone;
	undone = t;
	modified = 1;
	for(int i = 0; i < 26; i++)
		if(marks[i] > text.n)
			marks[i] = 0;
}

static void
putline(long i, int how)
{
	Line *l;
	Rune r;
	int n;

	l = text.e[i].l;
	if(how == 'n')
		Bprint(&out, "%ld\t", i);
	if(how != 'l'){
		Bwrite(&out, l->s, l->len);
		Bputc(&out, '\n');
		return;
	}
	for(long k = 0; k < l->len; k += n){
		n = 1;
		r = (uchar)l->s[k];
		if(r >= Runeself){
			if(fullrune(l->s + k, l->len - k))
				n = chartorune(&r, l->s + k);
			if(r != Runeerror && n > 1){
				Bwrite(&out, l->s + k, n);
				continue;
			}
			r = (uchar)l->s[k];
		}
		if(r == '\t')
			Bprint(&out, "\\t");
		else if(r == '\\')
			Bprint(&out, "\\\\");
		else if(r < ' ' || r >= 0x7F)
			Bprint(&out, "\\x%02x", r);
		else
			Bputc(&out, r);
	}
	Bprint(&out, "$\n");
}

/*
 * Regular expressions.
 */

/* the expression at cp up to delim (\delim the delimiter itself), compiled; empty is the last again. cp is left after it */
static void
getre(int delim)
{
	Reprog *p;

	re.n = 0;
	while(*cp != 0 && *cp != delim){
		if(*cp == '\\' && cp[1] != 0){
			if(cp[1] != delim)
				addc(&re, '\\');
			cp++;
		}
		addc(&re, *cp++);
	}
	if(*cp == delim)
		cp++;
	addc(&re, 0);
	if(re.n == 1){
		if(prog == nil)
			error("no pattern before");
		return;
	}
	if((p = regcomp(re.s)) == nil)
		error("%r");
	free(prog);
	prog = p;
}

/* whether line i matches from from on; where is in sub */
static int
search(long i, long from)
{
	Line *l;
	int r;

	check();
	l = text.e[i].l;
	memset(sub, 0, sizeof sub);
	sub[0].sp = l->s + from;
	sub[0].ep = l->s + l->len;
	if((r = regexec(prog, l->s, sub, nelem(sub))) < 0)
		error("out of memory");
	return r;
}

/*
 * Addresses.
 */

static void
blanks(void)
{
	while(*cp == ' ' || *cp == '\t')
		cp++;
}

static int
digit(int c)
{
	return c >= '0' && c <= '9';
}

static long
number(void)
{
	long n;

	for(n = 0; digit(*cp); cp++)
		if(n < 1L<<26)
			n = n*10 + *cp - '0';
	return n;
}

/* an address at cp, into *a; 0 if there's none */
static int
address(long *a)
{
	long v, i, k, n;
	int c, have;

	v = text.dot;
	have = 1;
	blanks();
	c = *cp;
	if(c == '.'){
		cp++;
	}else if(c == '$'){
		cp++;
		v = text.n;
	}else if(digit(c))
		v = number();
	else if(c == '/' || c == '?'){
		cp++;
		getre(c);
		for(i = 1; i <= text.n; i++){
			if(c == '/')
				k = (text.dot + i - 1) % text.n + 1;
			else
				for(k = text.dot - i; k < 1; k += text.n)
					;
			if(search(k, 0))
				break;
		}
		if(i > text.n)
			error("no match");
		v = k;
	}else if(c == '\''){
		cp++;
		if(*cp < 'a' || *cp > 'z' || marks[*cp - 'a'] == 0)
			error("no such mark");
		v = marks[*cp++ - 'a'];
	}else
		have = 0;
	for(;;){
		blanks();
		c = *cp;
		if(c != '+' && c != '-')
			break;
		cp++;
		n = digit(*cp) ? number() : 1;
		v += c == '+' ? n : -n;
		have = 1;
	}
	if(!have)
		return 0;
	if(v < 0 || v > text.n)
		error("line out of range");
	*a = v;
	return 1;
}

/* the command's addresses into a1 and a2 (both the current line if there are none), how many into na */
static void
range(void)
{
	a1 = a2 = text.dot;
	na = 0;
	blanks();
	if(*cp == ',' || *cp == '%' || *cp == ';'){
		a1 = *cp == ';' ? text.dot : 1;
		cp++;
		if(!address(&a2))
			a2 = text.n;
		na = 2;
	}else{
		if(!address(&a2))
			return;
		a1 = a2;
		na = 1;
	}
	while(*cp == ',' || *cp == ';'){
		if(*cp == ';')
			text.dot = a2;
		cp++;
		a1 = a2;
		if(!address(&a2))
			a2 = text.n;
		na = 2;
	}
}

/* the range must be lines that are there; from lo, 0 letting a, i and r work in an empty text */
static void
need(long lo)
{
	if(a1 > a2 || a1 < lo || a2 > text.n)
		error("line out of range");
}

/* the end of a command: p, n or l to print the current line then, 0 not to */
static int
ending(void)
{
	int how;

	blanks();
	how = 0;
	if(*cp == 'p' || *cp == 'n' || *cp == 'l'){
		how = *cp++;
		blanks();
	}
	if(*cp != 0)
		error("what is %s", cp);
	return how;
}

static void
finish(int how)
{
	if(how != 0){
		if(text.dot == 0)
			error("line out of range");
		putline(text.dot, how);
	}
}

/*
 * Commands.
 */

/* lines of input after line k, up to one that's just a dot */
static void
append(long k)
{
	text.dot = k;
	for(;;){
		newline.n = 0;
		if(!getline(&newline) || strcmp(newline.s, ".") == 0)
			break;
		insert1(k, newline.s, newline.n);
		text.dot = ++k;
	}
}

/* the file named after the command, or the one remembered; remembered if there wasn't one */
static char*
filename(void)
{
	blanks();
	if(*cp == 0){
		if(fname == nil)
			error("no file name");
		return fname;
	}
	if(fname == nil && (fname = strdup(cp)) == nil)
		error("out of memory");
	return cp;
}

static void
setname(char *name)
{
	char *s;

	if((s = strdup(name)) == nil)
		error("out of memory");
	free(fname);
	fname = s;
}

/* a file's lines after line k: its length */
static vlong
readfile(char *name, long k)
{
	Dir d;
	char *s, *nl;
	long n, k0, bad;
	vlong total;
	Ent *e;
	int fd;

	if((fd = open(name, OREAD)) < 0)
		error("%s: %r", name);
	if(dirfstat(fd, &d) == 0 && (d.mode & DMDIR)){
		close(fd);
		error("%s: is a directory", name);
	}
	total = 0;
	gtext.n = 0;
	do{
		if(gtext.cap - gtext.n < 65536){
			if((s = realloc(gtext.s, 2*gtext.cap + 65536)) == nil){
				close(fd);
				error("out of memory");
			}
			gtext.s = s;
			gtext.cap = 2*gtext.cap + 65536;
		}
		n = read(fd, gtext.s + gtext.n, gtext.cap - gtext.n);
		if(n > 0){
			gtext.n += n;
			total += n;
		}
	}while(n > 0);
	if(n < 0)
		errstr(errmsg, sizeof errmsg);
	close(fd);
	if(n < 0)
		error("%s: %.200s", name, errmsg);

	/* counted, then put in all at once */
	n = 0;
	for(s = gtext.s; s < gtext.s + gtext.n; s = nl + 1){
		n++;
		if((nl = memchr(s, '\n', gtext.s + gtext.n - s)) == nil)
			break;
	}
	k0 = k;
	if(n != 0){
		if((e = malloc(n*sizeof e[0])) == nil)
			error("out of memory");
		bad = 0;
		k = 0;
		for(s = gtext.s; k < n; s = nl + 1){
			if((nl = memchr(s, '\n', gtext.s + gtext.n - s)) == nil)
				nl = gtext.s + gtext.n;
			e[k].flag = 0;
			if((e[k].l = malloc(sizeof *e[k].l + (nl - s))) == nil){
				bad = 1;
				break;
			}
			e[k].l->ref = 1;
			e[k].l->len = nl - s;
			memmove(e[k++].l->s, s, nl - s);
		}
		if(!bad){
			changing();
			bad = !grow(&text, text.n + n);
		}
		if(bad){
			while(k > 0)
				drop(e[--k].l);
			free(e);
			error("out of memory");
		}
		insert(k0, e, n);
		free(e);
		text.dot = k0 + n;
	}
	free(gtext.s);
	memset(&gtext, 0, sizeof gtext);
	return total;
}

static void
writefile(char *name, long a, long b, int add)
{
	Biobuf *bp;
	vlong total;
	char why[ERRMAX];
	int fd, bad;

	fd = -1;
	if(add && (fd = open(name, OWRITE)) >= 0)
		seek(fd, 0, 2);
	if(fd < 0)
		fd = create(name, OWRITE, 0666);
	if(fd < 0)
		error("%s: %r", name);
	if((bp = Bfdopen(fd, OWRITE)) == nil){
		close(fd);
		error("out of memory");
	}
	total = 0;
	bad = 0;
	for(long i = a; i <= b && i >= 1 && !bad && !intr; i++){
		bad = Bwrite(bp, text.e[i].l->s, text.e[i].l->len) < 0 || Bputc(bp, '\n') < 0;
		total += text.e[i].l->len + 1;
	}
	if(!bad)
		bad = Bflush(bp) < 0;
	if(bad)
		snprint(why, sizeof why, "%r");
	Bterm(bp);
	check();
	if(bad)
		error("%s: write error: %s", name, why);
	if(!quiet)
		Bprint(&out, "%lld\n", total);
}

/* what replaces the match in sub, added to newline */
static void
putrep(void)
{
	char *s, *e;
	int g;

	e = rep.s + rep.n;
	for(s = rep.s; s < e; s++){
		g = -1;
		if(*s == '&')
			g = 0;
		else if(*s == '\\' && s+1 < e){
			s++;
			if(*s >= '1' && *s <= '9')
				g = *s - '0';
		}
		if(g < 0)
			addc(&newline, *s);
		else if(sub[g].sp != nil)
			addn(&newline, sub[g].sp, sub[g].ep - sub[g].sp);
	}
}

/* line i is newline now, which may be several: how many more */
static long
putnew(long i)
{
	char *s, *nl, *e;
	long k;

	e = newline.s + newline.n;
	s = newline.s;
	for(k = 0;; k++){
		nl = memchr(s, '\n', e - s);
		if(nl == nil)
			nl = e;
		if(k == 0)
			replace(i, s, nl - s);
		else
			insert1(i + k - 1, s, nl - s);
		if(nl == e)
			return k;
		s = nl + 1;
	}
}

/* s/re/to/flags */
static void
subst(void)
{
	Line *l;
	long i, k, from, nth, count;
	int delim, all, print, any, done;

	delim = *cp;
	if(delim == 0 || delim == ' ')
		error("no delimiter");
	cp++;
	getre(delim);
	rep.n = 0;
	while(*cp != 0 && *cp != delim){
		if(*cp == '\\'){
			if(cp[1] == 0)
				more();
			/* kept for putrep, which takes it away */
			addc(&rep, *cp++);
			if(*cp == 0)
				break;
		}
		addc(&rep, *cp++);
	}
	print = *cp == 0 ? 'p' : 0;
	if(*cp == delim)
		cp++;
	all = 0;
	nth = 1;
	for(;; cp++){
		if(*cp == 'g')
			all = 1;
		else if(digit(*cp)){
			nth = number();
			cp--;
		}else
			break;
	}
	any = 0;
	if(*cp != 0)
		print = ending();

	for(i = a1; i <= a2; i++){
		from = count = 0;
		done = 0;
		newline.n = 0;
		l = text.e[i].l;
		while(from <= l->len && search(i, from)){
			count++;
			/* what's before the match, then the match, or what replaces it */
			addn(&newline, l->s + from, sub[0].sp - (l->s + from));
			if(all || count == nth){
				putrep();
				done = 1;
			}else
				addn(&newline, sub[0].sp, sub[0].ep - sub[0].sp);
			from = sub[0].ep - l->s;
			/* nothing matched: on a character, which goes as it is */
			if(sub[0].ep == sub[0].sp){
				if(from < l->len){
					do
						addc(&newline, l->s[from++]);
					while(from < l->len && (l->s[from] & 0xC0) == 0x80);
				}else
					from++;
			}
			if(done && !all)
				break;
		}
		if(!done)
			continue;
		if(from < l->len)
			addn(&newline, l->s + from, l->len - from);
		k = putnew(i);
		i += k;
		a2 += k;
		text.dot = i;
		any = 1;
	}
	if(!any)
		error("no match");
	finish(print);
}

/* g/re/d, all at once: a delete each would take time that grows with the square of the lines */
static void
gdelete(void)
{
	long i, j;

	changing();
	for(i = j = 1; i <= text.n; i++){
		for(int m = 0; m < 26; m++)
			if(marks[m] == i)
				marks[m] = text.e[i].flag ? 0 : j;
		if(text.e[i].flag){
			drop(text.e[i].l);
			text.dot = j;
		}else
			text.e[j++] = text.e[i];
	}
	text.n = j - 1;
	if(text.dot > text.n)
		text.dot = text.n;
}

/* g/re/commands (v: the lines that don't match) */
static void
global(int want)
{
	char *s, *d;
	long n, any;
	int delim;

	if(ingl)
		error("g inside g");
	delim = *cp;
	if(delim == 0 || delim == ' ')
		error("no delimiter");
	cp++;
	getre(delim);
	/* the commands go on while a line ends with a \ that isn't itself after one */
	for(;;){
		s = cp + strlen(cp);
		for(n = 0; s - n > cp && s[-1-n] == '\\'; n++)
			;
		if((n & 1) == 0)
			break;
		more();
	}
	gcmd.n = 0;
	addn(&gcmd, cp, strlen(cp) + 1);
	for(s = d = gcmd.s; *s != 0; s++)
		if(s[0] != '\\' || s[1] != '\n')
			*d++ = *s;
	*d = 0;
	if(gcmd.s[0] == 0)
		strcpy(gcmd.s, "p");	/* there's always room: addn grows by more */
	any = 0;
	for(long i = 1; i <= text.n; i++){
		text.e[i].flag = i >= a1 && i <= a2 && search(i, 0) == want;
		any += text.e[i].flag;
	}
	if(any == 0)
		return;
	if(strcmp(gcmd.s, "d") == 0){
		gdelete();
		return;
	}
	ingl = 1;
	for(gcur = 1; gcur <= text.n;){
		if(!text.e[gcur].flag){
			gcur++;
			continue;
		}
		check();
		text.e[gcur].flag = 0;
		text.dot = gcur++;
		gp = gcmd.s;
		for(;;){
			cmd.n = 0;
			if(!getline(&cmd))
				break;
			cp = cmd.s;
			command();
		}
	}
	ingl = 0;
	gcur = 0;
}

/* m (move) or t (copy) after the address at cp */
static void
move(int copy)
{
	Ent *e;
	long to, n;
	int how;

	if(!address(&to))
		error("no address");
	how = ending();
	if(!copy && to >= a1 && to < a2)
		error("can't move lines into themselves");
	n = a2 - a1 + 1;
	if((e = malloc(n*sizeof e[0])) == nil)
		error("out of memory");
	changing();
	if(!grow(&text, text.n + n)){
		free(e);
		error("out of memory");
	}
	for(long i = 0; i < n; i++){
		e[i].l = text.e[a1+i].l;
		e[i].l->ref++;
		e[i].flag = 0;
	}
	insert(to, e, n);
	free(e);
	if(!copy){
		if(to < a1)
			delete(a1 + n, a2 + n);
		else{
			delete(a1, a2);
			to -= n;
		}
	}
	text.dot = to + n;
	finish(how);
}

static void
join(void)
{
	Line *l;

	if(a1 == a2)
		return;
	newline.n = 0;
	for(long i = a1; i <= a2; i++){
		l = text.e[i].l;
		addn(&newline, l->s, l->len);
	}
	replace(a1, newline.s, newline.n);
	delete(a1 + 1, a2);
	text.dot = a1;
}

static void
shell(void)
{
	char *argv[4];
	int pid, p;

	Bflush(&out);
	argv[0] = "rc";
	argv[1] = "-c";
	argv[2] = cp;
	argv[3] = nil;
	pid = fork();
	if(pid < 0)
		error("%r");
	if(pid == 0){
		exec("/bin/rc", argv);
		exits("no rc");
	}
	/* a ^C is the command's */
	do{
		intr = 0;
		p = waitpid();
	}while(p != pid && (p >= 0 || intr));
	intr = 0;
	if(!quiet)
		Bprint(&out, "!\n");
}

static void
unwritten(void)
{
	if(modified && !warned){
		warned = 1;
		error("changes not written");
	}
}

static void
command(void)
{
	char *name;
	vlong n;
	long i;
	int c, how;

	range();
	blanks();
	c = *cp;
	if(c != 0)
		cp++;
	if(c != 'q' && c != 'e' && c != 'h' && c != 'H')
		warned = 0;
	switch(c){
	case 0:
		/* just an address, or nothing: that line, or the next */
		if(na == 0)
			a2 = text.dot + 1;
		if(a2 < 1 || a2 > text.n)
			error("line out of range");
		text.dot = a2;
		putline(text.dot, 'p');
		break;
	case 'a':
	case 'i':
	case 'c':
		need(c == 'c');
		if(*cp != 0)
			error("what is %s", cp);
		if(c == 'c'){
			delete(a1, a2);
			a2 = a1 - 1;
		}else if(c == 'i' && a2 != 0)
			a2--;
		append(a2);
		if(c == 'c' && text.dot == 0 && text.n != 0)
			text.dot = 1;
		break;
	case 'd':
		need(1);
		how = ending();
		delete(a1, a2);
		text.dot = a1 <= text.n ? a1 : text.n;
		finish(how);
		break;
	case 'p':
	case 'n':
	case 'l':
		need(1);
		if((how = ending()) != 0)
			c = how;
		for(i = a1; i <= a2; i++){
			check();
			putline(i, c);
		}
		text.dot = a2;
		break;
	case '=':
		how = ending();
		Bprint(&out, "%ld\n", na != 0 ? a2 : text.n);
		finish(how);
		break;
	case 'j':
		if(na < 2)
			a2 = a1 + 1;
		need(1);
		how = ending();
		join();
		finish(how);
		break;
	case 'm':
	case 't':
		need(1);
		move(c == 't');
		break;
	case 'k':
		need(1);
		if(*cp < 'a' || *cp > 'z' || cp[1] != 0)
			error("a mark is a letter");
		marks[*cp - 'a'] = a2;
		break;
	case 's':
		need(1);
		subst();
		break;
	case 'g':
	case 'v':
		if(na == 0){
			a1 = 1;
			a2 = text.n;
		}
		need(1);
		global(c == 'g');
		break;
	case 'u':
		how = ending();
		undo();
		finish(how);
		break;
	case 'e':
	case 'E':
		if(c == 'e')
			unwritten();
		blanks();
		if(*cp != 0)
			setname(cp);
		name = filename();
		clear(&text);
		clear(&undone);
		canundo = 0;
		snapped = 1;
		memset(marks, 0, sizeof marks);
		modified = 0;
		n = readfile(name, 0);
		if(!quiet)
			Bprint(&out, "%lld\n", n);
		modified = 0;
		break;
	case 'r':
		if(na == 0)
			a2 = text.n;
		a1 = a2;
		need(0);
		n = readfile(filename(), a2);
		if(!quiet)
			Bprint(&out, "%lld\n", n);
		break;
	case 'w':
	case 'W':
		if(na == 0){
			a1 = 1;
			a2 = text.n;
		}
		if(text.n != 0)
			need(1);
		how = c == 'w' && *cp == 'q';
		if(how)
			cp++;
		if(*cp != 0 && *cp != ' ' && *cp != '\t')
			error("what is %s", cp);
		writefile(filename(), a1, a2, c == 'W');
		if(a1 <= 1 && a2 == text.n)
			modified = 0;
		if(how){
			Bflush(&out);
			exits(nil);
		}
		break;
	case 'f':
		blanks();
		if(*cp != 0)
			setname(cp);
		Bprint(&out, "%s\n", fname != nil ? fname : "");
		break;
	case 'q':
	case 'Q':
		ending();
		if(c == 'q')
			unwritten();
		Bflush(&out);
		exits(nil);
	case 'h':
		ending();
		if(errmsg[0] != 0)
			Bprint(&out, "%s\n", errmsg);
		break;
	case 'H':
		ending();
		explain = !explain;
		break;
	case 'P':
		ending();
		prompting = !prompting;
		break;
	case '!':
		shell();
		break;
	default:
		error("unknown command");
	}
}

static noreturn void
usage(void)
{
	fprint(2, "usage: ed [-] [-p prompt] [file]\n");
	exits("usage");
}

void
main(int argc, char *argv[])
{
	vlong n;

	ARGBEGIN{
	case 'p':
		prompt = EARGF(usage());
		prompting = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc > 0 && strcmp(argv[0], "-") == 0){
		quiet = 1;
		argc--;
		argv++;
	}
	if(argc > 1)
		usage();
	Binit(&out, 1, OWRITE);
	notify(note);
	if(!grow(&text, 0))
		sysfatal("out of memory");
	if(argc == 1){
		snapped = 1;
		if(setjmp(top) == 0){
			setname(argv[0]);
			n = readfile(argv[0], 0);
			if(!quiet)
				Bprint(&out, "%lld\n", n);
		}else
			Bprint(&out, "?%s\n", argv[0]);
		modified = 0;
	}
	if(setjmp(top) != 0){
		ingl = 0;
		gcur = 0;
		intr = 0;
		Bprint(&out, "?\n");
		if(explain)
			Bprint(&out, "%s\n", errmsg);
	}
	for(;;){
		if(prompting)
			Bprint(&out, "%s", prompt);
		snapped = 0;
		wasdot = text.dot;
		cmd.n = 0;
		if(!getline(&cmd))
			break;
		cp = cmd.s;
		command();
	}
	/* the end of the input is a q */
	unwritten();
	Bflush(&out);
	exits(nil);
}
