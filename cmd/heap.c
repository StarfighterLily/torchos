#include <u.h>
#include <libc.h>

/*
 * heap: the break and malloc (Flare's heap, for the native kernel).
 * brk's limits; pages made by brk, written, freed and made again; a heap
 * copied by fork; then rounds of random malloc, realloc and free on a
 * table of blocks, after each of which the blocks still hold what was
 * put in them and the free ring is checked: in address order, no two
 * holes side by side (free joins them), and holes and blocks tiling the
 * arena from the end of BSS to the break; then, under limit mem, running
 * out and getting it all back. A line starting BAD is a bug. What it
 * prints is the same on every run: no addresses or sizes that move with
 * the build.
 */

enum {
	Hdr	= 16,		/* malloc's header before each block: two words */
	Nblk	= 40,		/* blocks in the random rounds */
	Nround	= 20,
	Nops	= 300,		/* operations a round */
	Nhole	= 1024,
	Big	= 64*1024,	/* a block when running out */
	Nbig	= 1024,
};

typedef struct Blk Blk;
struct Blk {
	uchar	*p;
	usize	n;	/* what was asked for */
	int	gen;	/* the byte it was filled with */
};

static Blk blk[Nblk];
static uintptr haddr[Nhole];
static usize hlen[Nhole];
static char buf[4096];
static char err[ERRMAX];
static int nbad;
static uintptr arena;	/* where the heap starts: the end of BSS, to a page */
static u32 seed = 1;
extern char end[];
void main(int, char**);

static void
bad(char *what, char *why)
{
	print("BAD %s: %s\n", what, why);
	nbad++;
}

static void
check(char *what, int ok)
{
	if(ok)
		print("%s: ok\n", what);
	else
		bad(what, "bad");
}

static void
expect(char *what, char *got, char *want)
{
	char why[ERRMAX+64];

	if(strcmp(got, want) == 0){
		print("%s: %s\n", what, got[0] != 0 ? got : "ok");
		return;
	}
	snprint(why, sizeof why, "'%s', not '%s'", got, want);
	bad(what, why);
}

static char*
lasterr(void)
{
	snprint(err, sizeof err, "%r");
	return err;
}

/* the same numbers every run */
static u32
rnd(u32 n)
{
	seed = seed*1103515245 + 12345;
	return (seed >> 8) % n;
}

/* a child's status: "" for success */
static char*
reaped(int child)
{
	static char msg[ERRMAX+64];
	char *s;
	int n;

	while((n = await(msg, sizeof msg - 1)) >= 0){
		msg[n] = 0;
		if(atoi(msg) != child)
			continue;
		s = msg;
		for(int f = 0; f < 4; f++){	/* pid utime stime realtime */
			while(*s != ' ' && *s != 0)
				s++;
			while(*s == ' ')
				s++;
		}
		if(s[0] == '\'' && s[1] == '\'')
			return "";
		if(s[0] == '\'' && s[strlen(s) - 1] == '\''){	/* quoted as rc quotes: the inner quotes doubled */
			char *t = s;
			for(char *q = s + 1; q[1] != 0; q++){
				*t++ = *q;
				if(q[0] == '\'' && q[1] == '\'')
					q++;
			}
			*t = 0;
		}
		return s;
	}
	return "no such child";
}

/* the machine's committed pages, from /dev/sysstat */
static long
committed(void)
{
	char *p;
	int fd;
	long n;

	if((fd = open("/dev/sysstat", OREAD)) < 0)
		return -1;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	p = strstr(buf, " committed ");
	return p != nil ? strtol(p + 11, nil, 10) : -1;
}

/* the top of this process's BSS, from /proc/n/segment */
static uintptr
bsstop(void)
{
	char name[32], *p;
	int fd;
	long n;

	snprint(name, sizeof name, "/proc/%d/segment", getpid());
	if((fd = open(name, OREAD)) < 0)
		return 0;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	if((p = strstr(buf, "Bss ")) == nil)
		return 0;
	p += 4;
	while(*p == ' ')
		p++;
	p += 2;		/* R or W, and a space */
	strtol(p, &p, 16);	/* base */
	return strtol(p, nil, 16);
}

static void
limits(void)
{
	char local;

	expect("brk below BSS", brk(end - 4096*16) < 0 ? lasterr() : "moved", "bad arg in system call");
	expect("brk up to the stack", brk(&local) < 0 ? lasterr() : "moved", "out of memory");
	expect("brk to the top of where segments go", brk((void*)0x6fffff000000UL) < 0 ? lasterr() : "moved", "out of memory");
	expect("sbrk round the top of memory", sbrk(~(usize)0 - 4096) == (void*)-1 ? lasterr() : "moved", "out of memory");
	check("the break where it was", (uintptr)sbrk(0) == arena && bsstop() == arena);
}

/* pages made by brk are new and zero; given back, they're gone, and commit with them */
static void
pages(void)
{
	char *top;
	long c;
	int ok, pid;

	top = (char*)arena;
	c = committed();
	check("brk up a megabyte, a byte past a page", brk(top + 1024*1024 + 1) == 0 && bsstop() == arena + 1024*1024 + 4096);
	check("committed: 257 pages more", committed() - c == 257);
	ok = 1;
	for(int i = 0; i < 1024*1024 + 4096; i += 512)
		if(top[i] != 0)
			ok = 0;
	check("the pages are zero", ok);
	memset(top, 'w', 1024*1024 + 4096);
	check("brk back", brk(top) == 0 && bsstop() == arena && (uintptr)sbrk(0) == arena);
	check("committed: as before", committed() == c);

	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		top[0] = 'x';
		exits("wrote a freed page");
	}
	if(pid < 0){
		bad("fork", lasterr());
		return;
	}
	check("a write to a freed page faults", strncmp(reaped(pid), "sys: trap: fault write addr=0x", 30) == 0);

	check("brk up again", sbrk(4096) == top);
	check("the page is new: zero, not what was written", top[0] == 0 && top[4095] == 0);
	check("brk back", brk(top) == 0);
}

/*
 * The free ring: in address order, each hole joined to none beside it,
 * none over a block, and holes and blocks (each with its header) tiling
 * [arena, break). Returns a reason, nil if all is well.
 */
static char*
ring(void)
{
	static char why[128];
	uintptr at, top, a, e;
	int nh, h, i, found;

	nh = mallocholes(haddr, hlen, Nhole);
	if(nh > Nhole)
		return "more holes than heap can check";
	for(h = 1; h < nh; h++){
		if(haddr[h] <= haddr[h-1])
			return "the ring out of order";
		if(haddr[h-1] + hlen[h-1] == haddr[h])
			return "two holes side by side";
		if(haddr[h-1] + hlen[h-1] > haddr[h])
			return "two holes overlap";
	}
	for(i = 0; i < Nblk; i++){
		if(blk[i].p == nil)
			continue;
		if(msize(blk[i].p) < blk[i].n)
			return "a block smaller than was asked";
		a = (uintptr)blk[i].p - Hdr;
		e = (uintptr)blk[i].p + msize(blk[i].p);
		for(h = 0; h < nh; h++)
			if(haddr[h] < e && haddr[h] + hlen[h] > a)
				return "a hole over a block";
	}

	/* from the arena's start, each piece begins where the last ended */
	top = (uintptr)sbrk(0);
	h = 0;
	for(at = arena; at < top;){
		if(h < nh && haddr[h] == at){
			at += hlen[h++];
			continue;
		}
		found = 0;
		for(i = 0; i < Nblk; i++)
			if(blk[i].p != nil && (uintptr)blk[i].p - Hdr == at){
				at = (uintptr)blk[i].p + msize(blk[i].p);
				found = 1;
				break;
			}
		if(!found){
			snprint(why, sizeof why, "nothing at arena+0x%lx", at - arena);
			return why;
		}
	}
	if(at != top || h != nh)
		return "the arena not tiled to the break";
	return nil;
}

static void
fill(Blk *b, usize from)
{
	memset(b->p + from, b->gen, b->n - from);
}

static int
intact(Blk *b)
{
	for(usize i = 0; i < b->n; i++)
		if(b->p[i] != (uchar)b->gen)
			return 0;
	return 1;
}

/* mostly small, some middling, a few large */
static usize
size(void)
{
	switch(rnd(10)){
	case 0:
		return 1 + rnd(Big);
	case 1: case 2:
		return 1 + rnd(8192);
	default:
		return 1 + rnd(512);
	}
}

/* a fork's child has the heap as it was, and what it does there stays its own */
static void
forked(void)
{
	Blk *b;
	char *why;
	uintptr first;
	int pid, nh0;

	b = &blk[0];
	b->n = 3000;
	b->gen = 'p';
	if((b->p = malloc(b->n)) == nil){
		bad("malloc", "nil");
		return;
	}
	fill(b, 0);
	nh0 = mallocholes(haddr, hlen, Nhole);
	first = nh0 > 0 ? haddr[0] : 0;
	pid = rfork(RFPROC|RFFDG);
	if(pid == 0){
		if(!intact(b))
			exits("the child's copy differs");
		b->gen = 'c';
		fill(b, 0);
		free(b->p);
		b->p = nil;
		for(int i = 1; i < 8; i++){
			blk[i].n = 100*i;
			blk[i].gen = i;
			blk[i].p = malloc(blk[i].n);
			fill(&blk[i], 0);
		}
		if((why = ring()) != nil)
			exits(why);
		exits(nil);
	}
	if(pid < 0){
		bad("fork", lasterr());
		return;
	}
	expect("a heap copied by fork: the child's ring", reaped(pid), "");
	check("the parent's block as it was", intact(b));
	check("the parent's ring as it was", ring() == nil && mallocholes(haddr, hlen, Nhole) == nh0 && (nh0 == 0 || haddr[0] == first));
	free(b->p);
	b->p = nil;
}

static void
realloced(void)
{
	Blk *b;
	uchar *p;

	b = &blk[0];
	b->n = 100;
	b->gen = 'r';
	b->p = realloc(nil, b->n);
	check("realloc of nil is malloc", b->p != nil && msize(b->p) >= 100);
	fill(b, 0);
	p = b->p;
	b->n = 50;
	check("realloc smaller keeps the block", realloc(b->p, 50) == p && intact(b));
	b->n = 5000;
	b->p = realloc(p, b->n);
	check("realloc larger: what it held, copied", b->p != nil && memcmp(b->p, "rrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrr", 50) == 0);
	fill(b, 0);
	check("and the ring", ring() == nil);
	free(b->p);
	b->p = nil;
}

static void
rounds(void)
{
	Blk *b;
	uchar *np;
	usize n, old;
	char *why, what[64];
	int bad0, nmalloc, nrealloc, nfree, ok;

	bad0 = nbad;
	nmalloc = nrealloc = nfree = 0;
	for(int r = 0; r < Nround; r++){
		for(int op = 0; op < Nops; op++){
			b = &blk[rnd(Nblk)];
			if(b->p == nil){
				b->n = size();
				b->gen = 1 + rnd(255);
				if((b->p = malloc(b->n)) == nil){
					snprint(what, sizeof what, "round %d: malloc %zu", r, b->n);
					bad(what, "nil");
					return;
				}
				fill(b, 0);
				nmalloc++;
			}else if(rnd(3) == 0){
				old = b->n;
				n = size();
				if((np = realloc(b->p, n)) == nil){
					snprint(what, sizeof what, "round %d: realloc %zu", r, n);
					bad(what, "nil");
					return;
				}
				b->p = np;
				b->n = n;
				ok = 1;
				for(usize i = 0; i < (old < n ? old : n); i++)
					if(b->p[i] != (uchar)b->gen)
						ok = 0;
				if(!ok){
					snprint(what, sizeof what, "round %d: realloc", r);
					bad(what, "what it held is lost");
				}
				if(n > old)
					fill(b, old);
				nrealloc++;
			}else{
				free(b->p);
				b->p = nil;
				nfree++;
			}
		}
		for(int i = 0; i < Nblk; i++)
			if(blk[i].p != nil && !intact(&blk[i])){
				snprint(what, sizeof what, "round %d: block %d", r, i);
				bad(what, "changed");
			}
		if((why = ring()) != nil){
			snprint(what, sizeof what, "round %d", r);
			bad(what, why);
		}
	}
	if(nbad == bad0)
		print("%d rounds of %d: every block kept, the ring right after each: ok\n", Nround, Nops);
	check("malloc, realloc and free each tried many times", nmalloc > 1000 && nrealloc > 300 && nfree > 1000);

	for(int i = 0; i < Nblk; i++){
		free(blk[i].p);
		blk[i].p = nil;
	}
	check("all freed: one hole, the arena", mallocholes(haddr, hlen, Nhole) == 1 &&
		haddr[0] == arena && haddr[0] + hlen[0] == (uintptr)sbrk(0));
}

/*
 * Run out under limit mem, in a child (a limit is only ever lowered):
 * malloc says nil and the break says why; everything freed is one hole
 * again, and the same blocks fit in it without the break moving.
 */
static void
runout(void)
{
	static void *big[Nbig];
	char name[32];
	uintptr brk0;
	int fd, n, pid;

	pid = rfork(RFPROC|RFFDG);
	if(pid < 0){
		bad("fork", lasterr());
		return;
	}
	if(pid != 0){
		expect("run out under limit mem, and get it all back", reaped(pid), "");
		return;
	}
	snprint(name, sizeof name, "/proc/%d/ctl", getpid());
	if((fd = open(name, OWRITE)) < 0 || fprint(fd, "limit mem 16m") < 0)
		exits(lasterr());
	close(fd);
	for(n = 0; n < Nbig; n++)
		if((big[n] = malloc(Big)) == nil)
			break;
	if(n == 0 || n == Nbig)
		exits("didn't run out");
	if(strcmp(lasterr(), "limit mem 16777216 reached") != 0)
		exits(err);
	brk0 = (uintptr)sbrk(0);
	for(int i = 0; i < n; i++)
		free(big[i]);
	if(mallocholes(haddr, hlen, Nhole) != 1 || haddr[0] != arena || haddr[0] + hlen[0] != brk0)
		exits("not one hole after");
	for(int i = 0; i < n; i++)
		if((big[i] = malloc(Big)) == nil)
			exits("not all back");
	if((uintptr)sbrk(0) != brk0)
		exits("the break moved");
	exits(nil);
}

void
main(int argc, char **argv)
{
	USED(argc);
	USED(argv);
	arena = ((uintptr)end + 4095) & ~4095UL;
	limits();
	pages();
	realloced();
	forked();
	rounds();
	runout();
	if(nbad > 0)
		exits("bad");
	exits(nil);
}
