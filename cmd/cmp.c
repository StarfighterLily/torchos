#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * cmp [-lLs] a b [offset1 [offset2]]: whether two files are the same,
 * byte for byte. Says where they first differ, or that one ends first;
 * nothing if they're the same. - is standard input.
 */

enum {
	Bufsize	= 64*1024,
};

static uchar ba[Bufsize], bb[Bufsize];

static noreturn void
usage(void)
{
	fprint(2, "usage: cmp [-lLs] file1 file2 [offset1 [offset2]]\n");
	exits("usage");
}

static int
opened(char *name)
{
	int fd;

	if(strcmp(name, "-") == 0)
		return 0;
	if((fd = open(name, OREAD)) < 0){
		fprint(2, "cmp: %s: %r\n", name);
		exits("open");
	}
	return fd;
}

/* n bytes, as many reads as it takes: fewer only at the end */
static long
fill(int fd, uchar *b, long n, char *name)
{
	long got, r;

	for(got = 0; got < n; got += r){
		if((r = read(fd, b + got, n - got)) < 0){
			fprint(2, "cmp: error reading %s: %r\n", name);
			exits("read");
		}
		if(r == 0)
			break;
	}
	return got;
}

/* past the first off bytes, by reading if it's a pipe */
static void
skip(int fd, vlong off, uchar *b, char *name)
{
	long n;

	if(off == 0 || seek(fd, off, 0) == off)
		return;
	while(off > 0){
		n = off < Bufsize ? off : Bufsize;
		if(fill(fd, b, n, name) < n)
			return;
		off -= n;
	}
}

static vlong
number(char *s)
{
	vlong v;

	v = strtol(s, &s, 0);
	if(*s != 0 || v < 0)
		usage();
	return v;
}

void
main(int argc, char *argv[])
{
	Biobuf out;
	char *a, *b;
	int fa, fb, lflag, Lflag, sflag, differ;
	long na, nb, n;
	vlong at, oa, ob, line;

	lflag = Lflag = sflag = 0;
	ARGBEGIN{
	case 'l':
		lflag = 1;
		break;
	case 'L':
		Lflag = 1;
		break;
	case 's':
		sflag = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc < 2 || argc > 4)
		usage();
	a = argv[0];
	b = argv[1];
	oa = argc > 2 ? number(argv[2]) : 0;
	ob = argc > 3 ? number(argv[3]) : 0;
	fa = opened(a);
	fb = opened(b);
	if(fa == fb)
		usage();
	skip(fa, oa, ba, a);
	skip(fb, ob, bb, b);
	Binit(&out, 1, OWRITE);
	differ = 0;
	at = 0;
	line = 1;
	for(;;){
		na = fill(fa, ba, sizeof ba, a);
		nb = fill(fb, bb, sizeof bb, b);
		n = na < nb ? na : nb;
		if(Lflag || lflag || memcmp(ba, bb, n) != 0)
			for(long i = 0; i < n; i++){
				if(ba[i] == bb[i]){
					line += ba[i] == '\n';
					continue;
				}
				differ = 1;
				if(sflag)
					exits("differ");
				if(lflag){
					Bprint(&out, "%6lld %02x %02x\n", at + i + 1, ba[i], bb[i]);
					line += ba[i] == '\n';
					continue;
				}
				Bprint(&out, "%s %s differ: byte %lld", a, b, at + i + 1);
				if(Lflag)
					Bprint(&out, " line %lld", line);
				Bprint(&out, "\n");
				Bterm(&out);
				exits("differ");
			}
		at += n;
		if(na != nb){
			if(!sflag)
				Bprint(&out, "cmp: EOF on %s\n", na < nb ? a : b);
			differ = 1;
			break;
		}
		if(na == 0)
			break;
	}
	Bterm(&out);
	exits(differ ? "differ" : nil);
}
