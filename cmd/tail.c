#include <u.h>
#include <libc.h>

/*
 * tail [-N|+N|-n [+]N|-c [+]N] [-f] [file...]: the last N lines (10) or
 * bytes of each file, or with + all from line or byte N on. -f then
 * waits for more to be written to the (one) file. A file's end is found
 * from the end; what can't be gone back in, a pipe's, is read, keeping
 * as much as might be wanted.
 */

enum {
	Chunk	= 8192,
	Pause	= 250,		/* ms between looks at a file that's followed */
};

static char *buf;
static usize size;
static vlong want = 10;
static int bytes, fromstart, follow;

static noreturn void
usage(void)
{
	fprint(2, "usage: tail [-N | +N | -n [+]N | -c [+]N] [-f] [file...]\n");
	exits("usage");
}

static void
number(char *s)
{
	fromstart = *s == '+';
	if(*s == '+' || *s == '-')
		s++;
	if(*s == 0)
		usage();
	for(want = 0; *s >= '0' && *s <= '9'; s++)
		if(want < 1LL<<56)
			want = want*10 + *s - '0';
	if(*s != 0)
		usage();
}

static void
room(usize n)
{
	char *p;

	if(n <= size)
		return;
	if((p = realloc(buf, n)) == nil)
		sysfatal("out of memory");
	buf = p;
	size = n;
}

static void
put(char *p, long n)
{
	if(n > 0 && write(1, p, n) != n)
		sysfatal("write error: %r");
}

static int
copy(int fd)
{
	long n;

	while((n = read(fd, buf, Chunk)) > 0)
		put(buf, n);
	return n;
}

/*
 * How many of the last n bytes at p are wanted: -1 if all of them are,
 * and maybe more before. *left is how many lines are still to be found;
 * the newline the whole text ends with, if last, doesn't start one.
 */
static long
back(char *p, long n, vlong *left, int last)
{
	for(long i = n - 1; i >= 0; i--)
		if(p[i] == '\n' && !(last && i == n - 1) && --*left == 0)
			return n - 1 - i;
	return -1;
}

/* where the last want lines or bytes start, in a file from start to end */
static vlong
backwards(int fd, vlong start, vlong end)
{
	vlong at, left;
	long n, k;

	if(bytes)
		return end - start > want ? end - want : start;
	left = want;
	for(at = end; at > start; at -= n){
		n = at - start < Chunk ? at - start : Chunk;
		if(seek(fd, at - n, 0) < 0)
			return -1;
		for(k = 0; k < n; ){
			long r = read(fd, buf + k, n - k);
			if(r < 0)
				return -1;
			if(r == 0)	/* it's shorter than it was */
				return start;
			k += r;
		}
		if((k = back(buf, n, &left, at == end)) >= 0)
			return at - k;
	}
	return start;
}

/* the end of what can only be read once: what may be wanted is kept, and the rest dropped now and then */
static int
stream(int fd)
{
	usize n, high;
	vlong left;
	long r, k;

	n = 0;
	high = 4*Chunk;
	for(;;){
		room(n + Chunk);
		r = read(fd, buf + n, Chunk);
		if(r > 0){
			n += r;
			if(n < high)
				continue;
		}
		if(want == 0)
			k = 0;
		else if(bytes)
			k = want < (vlong)n ? (long)want : -1;
		else{
			left = want;
			k = back(buf, n, &left, 1);
		}
		if(k >= 0){
			memmove(buf, buf + n - k, k);
			n = k;
		}
		if(r <= 0)
			break;
		high = 2*n > 4*Chunk ? 2*n : 4*Chunk;
	}
	put(buf, n);
	return r;
}

/* from line or byte want on, counted from 1 */
static int
forwards(int fd)
{
	vlong left;
	long n, k;

	left = want > 0 ? want - 1 : 0;
	while(left > 0){
		if((n = read(fd, buf, Chunk)) <= 0)
			return n;
		if(bytes){
			k = left < n ? left : n;
			left -= k;
		}else
			for(k = 0; k < n && left > 0; k++)
				if(buf[k] == '\n')
					left--;
		put(buf + k, n - k);
	}
	return copy(fd);
}

static int
tail(int fd)
{
	Dir d;
	vlong at;

	room(Chunk);
	if(fromstart)
		return forwards(fd);
	if(want == 0 && !follow)
		return 0;
	if(dirfstat(fd, &d) == 0 && d.length > 0 && (at = seek(fd, 0, 1)) >= 0){
		if(at > d.length)
			at = d.length;
		if((at = want == 0 ? d.length : backwards(fd, at, d.length)) < 0 || seek(fd, at, 0) < 0)
			return -1;
		return copy(fd);
	}
	return stream(fd);
}

static int
wait4more(int fd)
{
	Dir d;

	for(;;){
		if(copy(fd) < 0)
			return -1;
		if(sleep(Pause) < 0)
			return 0;
		/* cut short, as a log that's begun again is */
		if(dirfstat(fd, &d) < 0)
			return -1;
		if(d.length < seek(fd, 0, 1))
			seek(fd, 0, 0);
	}
}

void
main(int argc, char *argv[])
{
	char *status;
	int fd, r;

	if(argc > 1 && (argv[1][0] == '-' || argv[1][0] == '+') && argv[1][1] >= '0' && argv[1][1] <= '9'){
		number(argv[1]);
		argv++;
		argc--;
	}
	ARGBEGIN{
	case 'n':
		bytes = 0;
		number(EARGF(usage()));
		break;
	case 'c':
		bytes = 1;
		number(EARGF(usage()));
		break;
	case 'f':
		follow = 1;
		break;
	default:
		usage();
	}ARGEND
	if(follow && argc != 1)
		usage();
	status = nil;
	if(argc == 0 && tail(0) < 0){
		fprint(2, "tail: error reading <stdin>: %r\n");
		status = "errors";
	}
	for(int i = 0; i < argc; i++){
		if((fd = open(argv[i], OREAD)) < 0){
			fprint(2, "tail: %s: %r\n", argv[i]);
			status = "errors";
			continue;
		}
		if(argc > 1)
			print("%s==> %s <==\n", i > 0 ? "\n" : "", argv[i]);
		r = tail(fd);
		if(r >= 0 && follow)
			r = wait4more(fd);
		if(r < 0){
			fprint(2, "tail: error reading %s: %r\n", argv[i]);
			status = "errors";
		}
		close(fd);
	}
	exits(status);
}
