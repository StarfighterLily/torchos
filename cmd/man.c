#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * man [-aw] [section] name ...: the manual's pages, from /sys/man (man(1)).
 * The pages are roff, in the -man macros as Plan 9 used them; this is
 * enough of nroff to show them: text is filled to Width, a .TP's tag
 * shares its line with the text when it fits, and fonts are dropped, so
 * what comes out is plain text for the serial line or a window.
 */

enum {
	Width	= 78,		/* a line's most: a Lantern window's 80 columns, less a little */
	Body	= 4,		/* a section's text, under its heading */
	Tagw	= 7,		/* .TP's and .IP's indent, unless .TF said */
	Maxtagw	= 26,		/* .TF's most: past it a tag has a line of its own */
	Exind	= 4,		/* .EX's examples, within the text */
	Maxrs	= 8,
	Maxout	= 4096,
	Maxargs	= 32,
	Nbsp	= 0x1f,		/* \  till the line is printed: a space no line breaks at */
	Dq	= 0x1e,		/* \(dq till then: a quote that doesn't quote a macro's argument */
};

static Biobuf out;

/* the line being filled */
static char line[Maxout];
static int nline;
static int col;			/* its width, in characters */

static int base;		/* the left margin: Body, and .RS's */
static int ind;			/* the text's: base, or past a tag */
static int tagw;		/* .TF's, or Tagw */
static int fill;		/* filled, or as it is (.EX, .nf) */
static int ex;			/* an example: Exind further in */
static int intag;		/* the next line in is a .TP's tag */
static int gap;			/* a blank line is owed */
static int pd;			/* blank lines between paragraphs (.PD) */
static int printed;		/* anything: the first line has no blank before it */
static int fresh;		/* a heading, and nothing yet under it */
static int rs[Maxrs];
static int nrs;

static void
usage(void)
{
	fprint(2, "usage: man [-aw] [section] name ...\n");
	exits("usage");
}

static int
width(char *s)
{
	int n;

	for(n = 0; *s != 0; s++)
		n += ((uchar)*s & 0xc0) != 0x80;
	return n;
}

static void
put(char *s)
{
	int n;

	n = strlen(s);
	if(nline + n >= Maxout)
		n = Maxout - 1 - nline;
	memmove(line + nline, s, n);
	nline += n;
	col += width(s);
}

static void
pad(int to)
{
	while(col < to && nline < Maxout - 1){
		line[nline++] = ' ';
		col++;
	}
}

/* the line out, if there's one */
static void
flushline(void)
{
	if(nline == 0)
		return;
	for(int i = 0; i < nline; i++)
		if(line[i] == Nbsp)
			line[i] = ' ';
		else if(line[i] == Dq)
			line[i] = '"';
	while(nline > 0 && line[nline-1] == ' ')
		nline--;
	Bwrite(&out, line, nline);
	Bputc(&out, '\n');
	nline = col = 0;
	printed = 1;
}

/* a new line begins: the blank owed before it, and its indent */
static void
begin(int at)
{
	if(gap && printed)
		Bputc(&out, '\n');
	gap = 0;
	fresh = 0;
	pad(at);
}

/* a paragraph's break: a blank line, if .PD hasn't said none and a heading isn't just above */
static void
para(void)
{
	flushline();
	if(pd && !fresh)
		gap = 1;
}

static void
word(char *w)
{
	int n;

	n = width(w);
	if(nline > 0 && col + 1 + n > Width && col > ind)
		flushline();
	if(nline == 0)
		begin(ind);
	else if(line[nline-1] != ' ')
		put(" ");
	put(w);
}

/* the troff escapes the pages use, as plain text */
static void
unescape(char *d, char *s)
{
	while(*s != 0){
		if(*s != '\\' || s[1] == 0){
			*d++ = *s++;
			continue;
		}
		s++;
		switch(*s++){
		case '-':
			*d++ = '-';
			break;
		case 'e':
		case '\\':
			*d++ = '\\';
			break;
		case ' ':
			*d++ = Nbsp;
			break;
		case '&':
		case '|':
		case '^':
			break;
		case 'f':
			/* a font: \fB, or \f(XX */
			if(*s == '(' && s[1] != 0 && s[2] != 0)
				s += 3;
			else if(*s != 0)
				s++;
			break;
		case '(':
			if(s[0] == 0 || s[1] == 0)
				break;
			if(strncmp(s, "dq", 2) == 0)
				*d++ = Dq;
			else if(strncmp(s, "mu", 2) == 0)
				d = strecpy(d, d + 3, "×");
			else if(strncmp(s, "em", 2) == 0)
				d = strecpy(d, d + 3, "--");
			else if(strncmp(s, "bu", 2) == 0)
				*d++ = '*';
			s += 2;
			break;
		default:
			*d++ = s[-1];
		}
	}
	*d = 0;
}

/* a line of text: filled, or as it is */
static void
text(char *s)
{
	char *w;
	int n;

	if(!fill){
		flushline();
		begin(ind + (ex ? Exind : 0));
		/* tabs to every eighth column, from where the line starts */
		n = col;
		for(; *s != 0; s++)
			if(*s == '\t')
				pad(n + (col - n + 8) / 8 * 8);
			else{
				line[nline++] = *s;
				col += ((uchar)*s & 0xc0) != 0x80;
				if(nline >= Maxout - 1)
					break;
			}
		if(nline == 0)
			line[nline++] = ' ';	/* a blank line in an example stays */
		flushline();
		return;
	}
	if(*s == 0){
		para();
		return;
	}
	if(*s == ' ' || *s == '\t')
		flushline();
	for(;;){
		while(*s == ' ' || *s == '\t')
			s++;
		if(*s == 0)
			break;
		w = s;
		while(*s != 0 && *s != ' ' && *s != '\t')
			s++;
		if(*s != 0)
			*s++ = 0;
		word(w);
	}
}

/* a .TP's tag has been read: the text beside it, or under it if it's too wide */
static void
endtag(void)
{
	intag = 0;
	ind = base + tagw;
	if(nline > 0 && col < ind)
		pad(ind);
	else
		flushline();
}

/* a macro's arguments, as roff splits them: by spaces, or in quotes */
static int
args(char *s, char **a, int max)
{
	int n;

	n = 0;
	while(n < max){
		while(*s == ' ' || *s == '\t')
			s++;
		if(*s == 0)
			break;
		if(*s == '"'){
			a[n++] = ++s;
			while(*s != 0 && *s != '"')
				s++;
		}else{
			a[n++] = s;
			while(*s != 0 && *s != ' ' && *s != '\t')
				s++;
		}
		if(*s != 0)
			*s++ = 0;
	}
	return n;
}

/* the words of .B, .I, .BR and the rest: one font's join with spaces, the alternating ones' without */
static void
fonts(char *m, char **a, int n, char *buf, int nbuf)
{
	char *p, *e;

	p = buf;
	e = buf + nbuf;
	buf[0] = 0;
	for(int i = 0; i < n; i++){
		if(i > 0 && m[1] == 0)
			p = strecpy(p, e, " ");
		p = strecpy(p, e, a[i]);
	}
}

static int
isfont(char *m)
{
	static char *f[] = {"B", "I", "R", "L", "BR", "RB", "BI", "IB", "IR", "RI", "LR", "RL", "IL", "LI", nil};

	for(int i = 0; f[i] != nil; i++)
		if(strcmp(m, f[i]) == 0)
			return 1;
	return 0;
}

static void
heading(char *s, int at)
{
	flushline();
	tagw = Tagw;
	base = ind = Body;
	nrs = 0;
	fill = 1;
	ex = 0;
	gap = 1;
	begin(at);
	put(s);
	flushline();
	fresh = 1;
}

/* a control line: what it says */
static void
macro(char *s)
{
	char *m, *a[Maxargs], buf[Maxout];
	int n;

	m = s;
	while(*s != 0 && *s != ' ' && *s != '\t')
		s++;
	if(*s != 0)
		*s++ = 0;
	n = args(s, a, nelem(a));
	if(isfont(m)){
		if(n == 0)
			return;		/* the next line's font: no matter here */
		fonts(m, a, n, buf, sizeof buf);
		text(buf);
		if(intag)
			endtag();
		return;
	}
	if(strcmp(m, "TH") == 0){
		flushline();
		begin(0);
		put(n > 0 ? a[0] : "");
		if(n > 1){
			put("(");
			put(a[1]);
			put(")");
		}
		flushline();
	}else if(strcmp(m, "SH") == 0 || strcmp(m, "SS") == 0){
		fonts("B", a, n, buf, sizeof buf);
		heading(buf, m[1] == 'H' ? 0 : Body / 2);
	}else if(strcmp(m, "PP") == 0 || strcmp(m, "LP") == 0 || strcmp(m, "P") == 0){
		para();
		ind = base;
		intag = 0;
	}else if(strcmp(m, "TP") == 0){
		para();
		ind = base;
		intag = 1;
	}else if(strcmp(m, "IP") == 0){
		para();
		ind = base;
		if(n > 0 && a[0][0] != 0){
			word(a[0]);
			endtag();
		}else
			ind = base + tagw;
	}else if(strcmp(m, "TF") == 0){
		tagw = n > 0 ? width(a[0]) + 2 : Tagw;
		if(tagw > Maxtagw)
			tagw = Tagw;
	}else if(strcmp(m, "PD") == 0)
		pd = n == 0 || atoi(a[0]) != 0;
	else if(strcmp(m, "RS") == 0){
		flushline();
		if(nrs < Maxrs)
			rs[nrs++] = base;
		base = ind > base ? ind : base + Tagw;
		ind = base;
	}else if(strcmp(m, "RE") == 0){
		flushline();
		if(nrs > 0)
			base = rs[--nrs];
		ind = base;
	}else if(strcmp(m, "EX") == 0 || strcmp(m, "nf") == 0){
		flushline();
		fill = 0;
		ex = m[0] == 'E';
	}else if(strcmp(m, "EE") == 0 || strcmp(m, "fi") == 0){
		flushline();
		fill = 1;
		ex = 0;
	}else if(strcmp(m, "br") == 0)
		flushline();
	else if(strcmp(m, "sp") == 0){
		flushline();
		gap = 1;
	}
	/* anything else (.\" too) is nothing here */
}

static void
format(char *path)
{
	Biobuf *in;
	char *l, *s;
	int n;

	if((in = Bopen(path, OREAD)) == nil){
		fprint(2, "man: %s: %r\n", path);
		return;
	}
	nline = col = 0;
	base = ind = 0;
	tagw = Tagw;
	fill = pd = 1;
	ex = intag = gap = nrs = 0;
	/* Brdstr, not Brdline: a page's last line needn't end in a newline */
	while((l = Brdstr(in, '\n', 1)) != nil){
		n = strlen(l);
		if(n > 0 && l[n-1] == '\r')
			l[n-1] = 0;
		if((s = malloc(n + 1)) == nil)
			sysfatal("out of memory");
		unescape(s, l);
		if(s[0] == '.' || s[0] == '\'')
			macro(s + 1);
		else{
			text(s);
			if(intag && s[0] != 0)
				endtag();
		}
		free(s);
		free(l);
	}
	flushline();
	Bterm(in);
}

/* does the page's NAME line, "a, b \- what they are", have the name? */
static int
names(char *path, char *name)
{
	Biobuf *in;
	char *l, *p, *q;
	int next, yes;

	if((in = Bopen(path, OREAD)) == nil)
		return 0;
	next = yes = 0;
	while(!yes && (l = Brdstr(in, '\n', 1)) != nil){
		if(next){
			for(p = l; !yes && *p != 0; p = q){
				for(q = p; *q != 0 && *q != ',' && *q != ' '; q++)
					;
				yes = (usize)(q - p) == strlen(name) && strncmp(p, name, q - p) == 0;
				if(*q != ',')
					break;
				while(*q == ',' || *q == ' ')
					q++;
			}
			free(l);
			break;
		}
		next = strcmp(l, ".SH NAME") == 0;
		free(l);
	}
	Bterm(in);
	return yes;
}

static void
show(char *path, int where)
{
	if(where)
		Bprint(&out, "%s\n", path);
	else{
		if(printed)
			Bputc(&out, '\n');
		format(path);
	}
}

/* the pages in a section that have the name in their NAME lines: how many were shown */
static int
search(char *section, char *name, int all, int where)
{
	char path[512];
	Dir *d;
	long n;
	int fd, found;

	snprint(path, sizeof path, "/sys/man/%s", section);
	if((fd = open(path, OREAD)) < 0)
		return 0;
	found = 0;
	while((n = dirread(fd, &d)) > 0){
		for(long i = 0; i < n && (all || !found); i++){
			snprint(path, sizeof path, "/sys/man/%s/%s", section, d[i].name);
			if(!(d[i].mode & DMDIR) && names(path, name)){
				show(path, where);
				found++;
			}
		}
		free(d);
	}
	close(fd);
	return found;
}

/*
 * name in that section, or the first section that has it, or all of
 * them: 1 if there was one. A page may be for several names (tail is on
 * head's): they're looked for if no page is called that.
 */
static int
page(char *name, char *section, int all, int where)
{
	static char *sections[] = {"1", "2", "3", "4", "6", "8", nil};
	char *one[] = {section, nil}, **s, path[512];
	Dir d;
	int found;

	found = 0;
	for(s = section != nil ? one : sections; *s != nil; s++){
		snprint(path, sizeof path, "/sys/man/%s/%s", *s, name);
		if(dirstat(path, &d) < 0 || (d.mode & DMDIR))
			continue;
		show(path, where);
		found = 1;
		if(!all)
			break;
	}
	if(!found)
		for(s = section != nil ? one : sections; *s != nil && (all || !found); s++)
			found |= search(*s, name, all, where) != 0;
	if(!found)
		fprint(2, "man: %s: no manual page\n", name);
	return found;
}

void
main(int argc, char *argv[])
{
	char *section, *p;
	int all, where, ok;
	Dir d;

	all = 0;
	where = 0;
	ARGBEGIN{
	case 'a':
		all = 1;
		break;
	case 'w':
		where = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc == 0)
		usage();
	Binit(&out, 1, OWRITE);
	ok = 1;
	for(int i = 0; i < argc; i++){
		section = nil;
		if(i + 1 < argc && argv[i][0] >= '1' && argv[i][0] <= '8' && argv[i][1] == 0)
			section = argv[i++];
		if((p = strchr(argv[i], '(')) != nil){
			*p++ = 0;
			section = p;
			if((p = strchr(p, ')')) != nil)
				*p = 0;
		}
		if(strchr(argv[i], '/') == nil){
			ok &= page(argv[i], section, all, where);
			continue;
		}
		/* a page by its path */
		if(dirstat(argv[i], &d) < 0 || (d.mode & DMDIR)){
			fprint(2, "man: %s: no manual page\n", argv[i]);
			ok = 0;
		}else if(where)
			Bprint(&out, "%s\n", argv[i]);
		else
			format(argv[i]);
	}
	Bterm(&out);
	exits(ok ? nil : "no manual page");
}
