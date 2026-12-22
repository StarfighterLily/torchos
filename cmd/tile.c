#include <u.h>
#include <libc.h>

/*
 * tile [-c]: Lantern's windows kept side by side (window(1)): the first
 * large on the left and the rest stacked on the right, or with -c in
 * columns of the same width. Only shown windows that aren't docked are
 * arranged, in the order they were made. One moved or resized by anyone
 * else is left where it's put, until it's maximized (Super+Up), which
 * puts it back in the arrangement. Lantern does the placing: this only
 * writes move and size to the windows' ctl files, as /n/lantern/wait
 * says they come and go.
 */

enum {
	Maxwin	= 64,
};

typedef struct Item Item;
struct Item {
	int	id;
	int	hidden;
	int	dock;
	int	floating;	/* put somewhere by hand: not arranged */
	int	x, y, w, h;	/* where it was put: its corner, and its size inside */
};

static Item items[Maxwin];
static int nitem;
static int columns;

static void
usage(void)
{
	fprint(2, "usage: tile [-c]\n");
	exits("usage");
}

static Item*
find(int id)
{
	for(int i = 0; i < nitem; i++)
		if(items[i].id == id)
			return &items[i];
	return nil;
}

static void
readfile(char *name, char *buf, int n)
{
	int fd;
	long k;

	buf[0] = 0;
	if((fd = open(name, OREAD)) < 0)
		return;
	k = read(fd, buf, n - 1);
	close(fd);
	buf[k > 0 ? k : 0] = 0;
}

/* what window id's ctl says of it: its size and place too */
static void
learn(Item *it)
{
	char name[64], buf[512], *l[12], *f[6];
	int n;

	snprint(name, sizeof name, "/n/lantern/%d/ctl", it->id);
	readfile(name, buf, sizeof buf);
	n = getfields(buf, l, nelem(l), 1, "\n");
	for(int i = 0; i < n; i++){
		if(strcmp(l[i], "hidden") == 0)
			it->hidden = 1;
		else if(strcmp(l[i], "shown") == 0)
			it->hidden = 0;
		else if(strncmp(l[i], "dock ", 5) == 0)
			it->dock = 1;
		else if(tokenize(l[i], f, nelem(f)) == 3){
			if(strcmp(f[0], "size") == 0){
				it->w = atoi(f[1]);
				it->h = atoi(f[2]);
			}else if(strcmp(f[0], "move") == 0){
				it->x = atoi(f[1]);
				it->y = atoi(f[2]);
			}
		}
	}
}

static void
add(int id)
{
	Item *it;
	int i;

	if(find(id) != nil || nitem == Maxwin)
		return;
	/* by number */
	for(i = nitem; i > 0 && items[i-1].id > id; i--)
		items[i] = items[i-1];
	it = &items[i];
	nitem++;
	memset(it, 0, sizeof *it);
	it->id = id;
	learn(it);
}

static void
scan(void)
{
	Dir *d;
	long n;
	int fd;

	nitem = 0;
	if((fd = open("/n/lantern", OREAD)) < 0)
		sysfatal("/n/lantern: %r");
	while((n = dirread(fd, &d)) > 0){
		for(long i = 0; i < n; i++)
			if(d[i].name[0] >= '1' && d[i].name[0] <= '9')
				add(atoi(d[i].name));
		free(d);
	}
	close(fd);
}

/* put it there, frame and all, and remember where Lantern did */
static void
put(Item *it, int x, int y, int w, int h, int border, int title)
{
	char name[64];
	int fd;

	snprint(name, sizeof name, "/n/lantern/%d/ctl", it->id);
	if((fd = open(name, OWRITE)) < 0)
		return;
	fprint(fd, "size %d %d", w - 2*border, h - 2*border - title);
	fprint(fd, "move %d %d", x, y);
	close(fd);
	learn(it);
}

static void
arrange(void)
{
	char buf[512], *l[8], *f[6];
	Item *a[Maxwin];
	int n, k, fx, fy, fw, fh, border, title, w;

	readfile("/n/lantern/ctl", buf, sizeof buf);
	fx = fy = fw = fh = border = title = 0;
	k = getfields(buf, l, nelem(l), 1, "\n");
	/* its facts are lines starting # (lantern(4)) */
	for(int i = 0; i < k; i++){
		n = tokenize(l[i], f, nelem(f));
		if(n < 1 || strcmp(f[0], "#") != 0)
			continue;
		if(n == 6 && strcmp(f[1], "free") == 0){
			fx = atoi(f[2]);
			fy = atoi(f[3]);
			fw = atoi(f[4]);
			fh = atoi(f[5]);
		}else if(n == 4 && strcmp(f[1], "frame") == 0){
			border = atoi(f[2]);
			title = atoi(f[3]);
		}
	}
	n = 0;
	for(int i = 0; i < nitem; i++)
		if(!items[i].hidden && !items[i].dock && !items[i].floating)
			a[n++] = &items[i];
	if(n == 0 || fw <= 0 || fh <= 0)
		return;
	if(columns || n == 1){
		for(int i = 0; i < n; i++)
			put(a[i], fx + fw*i/n, fy, fw*(i+1)/n - fw*i/n, fh, border, title);
		return;
	}
	w = fw / 2;
	put(a[0], fx, fy, w, fh, border, title);
	for(int i = 1; i < n; i++)
		put(a[i], fx + w, fy + fh*(i-1)/(n-1), fw - w, fh*i/(n-1) - fh*(i-1)/(n-1), border, title);
}

/* a line of /n/lantern/wait: 1 if the windows are to be arranged again */
static int
change(char *line)
{
	char *p, *f[4];
	Item *it;
	int id, n;

	if(strcmp(line, "overflow") == 0){
		scan();
		return 1;
	}
	id = strtol(line, &p, 10);
	if(*p++ != ' ')
		return 0;
	if(strcmp(p, "new") == 0){
		add(id);
		return 1;
	}
	if((it = find(id)) == nil)
		return 0;
	if(strcmp(p, "deleted") == 0){
		nitem--;
		memmove(it, it + 1, (items + nitem - it) * sizeof *it);
		return 1;
	}
	n = tokenize(p, f, nelem(f));
	if(n == 1 && strcmp(f[0], "hidden") == 0)
		return !(it->hidden++);
	if(n == 1 && strcmp(f[0], "shown") == 0){
		n = it->hidden;
		it->hidden = 0;
		return n;
	}
	if(n == 2 && strcmp(f[0], "dock") == 0){
		it->dock = strcmp(f[1], "none") != 0;
		return 1;
	}
	if(n == 1 && strcmp(f[0], "max") == 0){
		it->floating = 0;
		return 1;
	}
	if(it->floating || it->dock || n != 3)
		return 0;
	/* moved or resized, and not by this */
	if((strcmp(f[0], "move") == 0 && (atoi(f[1]) != it->x || atoi(f[2]) != it->y))
	|| (strcmp(f[0], "resize") == 0 && (atoi(f[1]) != it->w || atoi(f[2]) != it->h))){
		it->floating = 1;
		return 1;
	}
	return 0;
}

void
main(int argc, char **argv)
{
	char buf[4096], *l[64];
	long n;
	int fd, k, again;

	ARGBEGIN{
	case 'c':
		columns = 1;
		break;
	default:
		usage();
	}ARGEND
	USED(argv);
	if(argc != 0)
		usage();
	if((fd = open("/n/lantern/wait", OREAD)) < 0)
		sysfatal("/n/lantern/wait: %r");
	scan();
	arrange();
	while((n = read(fd, buf, sizeof buf - 1)) > 0){
		buf[n] = 0;
		k = getfields(buf, l, nelem(l), 1, "\n");
		again = 0;
		for(int i = 0; i < k; i++)
			again |= change(l[i]);
		if(again)
			arrange();
	}
	exits(nil);
}
