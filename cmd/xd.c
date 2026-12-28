#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * xd [file...]: bytes in hex, 16 a line, with the text beside them and
 * the place in front; the lines after one that are the same as it are a
 * single *. The files are taken as one, and the last line is where it
 * ends.
 */

static Biobuf out;
static uchar line[16], last[16];
static int nline;
static vlong at;
static int same;		/* 1: there's a last; 2: and its * is out */

static void
put(void)
{
	if(same != 0 && nline == 16 && memcmp(line, last, 16) == 0){
		if(same == 1)
			Bprint(&out, "*\n");
		same = 2;
	}else{
		Bprint(&out, "%07llX ", at);
		for(int i = 0; i < 16; i++){
			if(i < nline)
				Bprint(&out, " %02X", line[i]);
			else
				Bprint(&out, "   ");
			if(i == 7)
				Bputc(&out, ' ');
		}
		Bprint(&out, "  ");
		for(int i = 0; i < nline; i++)
			Bputc(&out, line[i] >= ' ' && line[i] < 0x7F ? line[i] : '.');
		Bputc(&out, '\n');
		memmove(last, line, 16);
		same = 1;
	}
	at += nline;
	nline = 0;
}

static int
xd(int fd, char *name)
{
	static uchar buf[8192];
	long n;

	while((n = read(fd, buf, sizeof buf)) > 0){
		for(long i = 0; i < n; i++){
			line[nline++] = buf[i];
			if(nline == 16)
				put();
		}
		Bflush(&out);
	}
	if(n < 0)
		fprint(2, "xd: error reading %s: %r\n", name);
	return n;
}

void
main(int argc, char *argv[])
{
	char *status;
	int fd;

	ARGBEGIN{
	default:
		fprint(2, "usage: xd [file...]\n");
		exits("usage");
	}ARGEND
	Binit(&out, 1, OWRITE);
	status = nil;
	if(argc == 0 && xd(0, "<stdin>") < 0)
		status = "errors";
	for(; argc > 0; argc--, argv++){
		if((fd = open(*argv, OREAD)) < 0){
			fprint(2, "xd: %s: %r\n", *argv);
			status = "errors";
			continue;
		}
		if(xd(fd, *argv) < 0)
			status = "errors";
		close(fd);
	}
	if(nline > 0)
		put();
	Bprint(&out, "%07llX\n", at);
	if(Bterm(&out) < 0)
		sysfatal("write error: %r");
	exits(status);
}
