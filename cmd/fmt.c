#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * fmt [-j] [-w width] [file...]: paragraphs filled to a width (70). A
 * paragraph is lines one after another indented the same, and keeps its
 * indent; a blank line stays one. -j: lines aren't joined, only long
 * ones broken.
 */

static Biobuf in, out;
static int width = 70;
static int jflag;
static char *indent;		/* of the paragraph being made; nil between two */
static int nindent, wide;	/* its bytes, and its columns */
static int col;			/* 0: at a line's beginning */

static int
isblank(int c)
{
	return c == ' ' || c == '\t' || c == '\r';
}

static void
newline(void)
{
	if(col != 0)
		Bputc(&out, '\n');
	col = 0;
}

static void
word(char *s, int n)
{
	Rune r;
	int w;

	w = 0;
	for(int i = 0; i < n; w++)
		i += fullrune(s + i, n - i) ? chartorune(&r, s + i) : 1;
	if(col != 0 && col + 1 + w > width)
		newline();
	if(col == 0){
		Bwrite(&out, indent, nindent);
		col = wide;
	}else{
		Bputc(&out, ' ');
		col++;
	}
	Bwrite(&out, s, n);
	col += w;
}

static void
line(char *s, int n)
{
	char *p, *q, *e;

	e = s + n;
	for(p = s; p < e && isblank(*p); p++)
		;
	if(p == e){
		newline();
		Bputc(&out, '\n');
		free(indent);
		indent = nil;
		return;
	}
	if(jflag || indent == nil || nindent != p - s || memcmp(indent, s, nindent) != 0){
		newline();
		free(indent);
		nindent = p - s;
		if((indent = malloc(nindent + 1)) == nil)
			sysfatal("out of memory");
		memmove(indent, s, nindent);
		wide = 0;
		for(int i = 0; i < nindent; i++)
			wide = s[i] == '\t' ? (wide/8 + 1)*8 : wide + 1;
	}
	while(p < e){
		for(q = p; q < e && !isblank(*q); q++)
			;
		word(p, q - p);
		for(p = q; p < e && isblank(*p); p++)
			;
	}
}

static int
fmt(int fd, char *name)
{
	char *s;

	Binit(&in, fd, OREAD);
	while((s = Brdstr(&in, '\n', 1)) != nil){
		line(s, Blinelen(&in));
		free(s);
	}
	/* a file's end is a paragraph's */
	newline();
	free(indent);
	indent = nil;
	if(in.eof == 0)
		sysfatal("%s: a line too long: %r", name);
	if(in.eof < 0){
		fprint(2, "fmt: error reading %s: %r\n", name);
		return -1;
	}
	return 0;
}

static noreturn void
usage(void)
{
	fprint(2, "usage: fmt [-j] [-w width] [file...]\n");
	exits("usage");
}

void
main(int argc, char *argv[])
{
	char *status;
	int fd;

	ARGBEGIN{
	case 'j':
		jflag = 1;
		break;
	case 'w':
		if((width = atoi(EARGF(usage()))) <= 0)
			usage();
		break;
	default:
		usage();
	}ARGEND
	Binit(&out, 1, OWRITE);
	status = nil;
	if(argc == 0 && fmt(0, "<stdin>") < 0)
		status = "errors";
	for(; argc > 0; argc--, argv++){
		if((fd = open(*argv, OREAD)) < 0){
			fprint(2, "fmt: %s: %r\n", *argv);
			status = "errors";
			continue;
		}
		if(fmt(fd, *argv) < 0)
			status = "errors";
		close(fd);
	}
	if(Bterm(&out) < 0)
		sysfatal("write error: %r");
	exits(status);
}
