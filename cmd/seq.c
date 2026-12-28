#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * seq [-w] [first [step]] last: numbers, a line each, from first (1) by
 * step (1) until they'd pass last. -w: all as wide, by zeros in front.
 * They may have fractions, which are exact: each is kept as a whole
 * number of the smallest decimal place that any of them has.
 */

enum {
	Maxdigits = 18,		/* so that one step past last still fits */
};

typedef struct Num Num;
struct Num {
	int	neg;
	uvlong	v;
	int	places;		/* after the point */
	int	digits;		/* in v, zeros in front not counted */
};

static noreturn void
usage(void)
{
	fprint(2, "usage: seq [-w] [first [step]] last\n");
	exits("usage");
}

static Num
number(char *s)
{
	Num n;
	char *p;
	int point, any;

	memset(&n, 0, sizeof n);
	p = s;
	if(*p == '-' || *p == '+')
		n.neg = *p++ == '-';
	point = any = 0;
	for(; *p != 0; p++){
		if(*p == '.' && !point){
			point = 1;
			continue;
		}
		if(*p < '0' || *p > '9')
			sysfatal("%s isn't a number", s);
		any = 1;
		n.places += point;
		n.v = n.v*10 + *p - '0';
		n.digits += n.v != 0;
		if(n.digits > Maxdigits || n.places > Maxdigits)
			sysfatal("%s has too many digits", s);
	}
	if(!any)
		sysfatal("%s isn't a number", s);
	return n;
}

static vlong
scale(Num n, int places)
{
	for(; n.places < places; n.places++){
		n.v *= 10;
		n.digits += n.v != 0;
		if(n.digits > Maxdigits)
			sysfatal("too many digits in all");
	}
	return n.neg ? -(vlong)n.v : (vlong)n.v;
}

/* v, which has scaled places, with only shown of them */
static int
format(char *b, char *e, vlong v, int scaled, int shown, int width)
{
	uvlong u, unit;
	char *p;
	int n;

	u = v < 0 ? -(uvlong)v : (uvlong)v;
	for(; scaled > shown; scaled--)
		u /= 10;
	unit = 1;
	for(int i = 0; i < shown; i++)
		unit *= 10;
	p = b;
	if(v < 0)
		*p++ = '-';
	n = width - (p - b) - (shown > 0 ? shown + 1 : 0);
	p += snprint(p, e - p, "%0*llu", n > 1 ? n : 1, u/unit);
	if(shown > 0)
		p += snprint(p, e - p, ".%0*llu", shown, u%unit);
	return p - b;
}

void
main(int argc, char *argv[])
{
	static Biobuf out;
	Num first, step, last;
	vlong v, by, end;
	char b[128];
	int wflag, scaled, shown, width, n;

	/* not ARGBEGIN: -5 is a number */
	wflag = 0;
	argc--;
	argv++;
	for(; argc > 0 && argv[0][0] == '-' && strchr("0123456789.", argv[0][1]) == nil; argc--, argv++){
		if(strcmp(argv[0], "--") == 0){
			argc--;
			argv++;
			break;
		}
		if(strcmp(argv[0], "-w") != 0)
			usage();
		wflag = 1;
	}
	if(argc < 1 || argc > 3)
		usage();
	first = number(argc > 1 ? argv[0] : "1");
	step = number(argc > 2 ? argv[1] : "1");
	last = number(argv[argc-1]);
	shown = first.places > step.places ? first.places : step.places;
	scaled = last.places > shown ? last.places : shown;
	v = scale(first, scaled);
	by = scale(step, scaled);
	end = scale(last, scaled);
	if(by == 0)
		sysfatal("a step of 0");
	width = 0;
	if(wflag){
		width = format(b, b + sizeof b, v, scaled, shown, 0);
		if((n = format(b, b + sizeof b, end, scaled, shown, 0)) > width)
			width = n;
	}
	Binit(&out, 1, OWRITE);
	for(; by > 0 ? v <= end : v >= end; v += by){
		n = format(b, b + sizeof b, v, scaled, shown, width);
		b[n] = '\n';
		if(Bwrite(&out, b, n + 1) < 0)
			break;
	}
	if(Bterm(&out) < 0)
		sysfatal("write error: %r");
	exits(nil);
}
