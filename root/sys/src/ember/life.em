// life.em: Conway's Life, in a window of Lantern's (lantern(1)), in Ember (docs/ember.md). The grid is 48 by 32
// and wraps at its edges; a live cell's colour says how long it has lived. The left button changes the cell under
// it; space runs it and stops it, a generation each 100 ms; n is one generation; c clears it; q ends it, saying
// how far it got.
//
//	ec -l gfx /sys/src/ember/life.em && ./life
#include <u.h>
#include <libc.h>
#include <gfx.h>

enum {
	Cols	= 48,
	Rows	= 32,
	Tick	= 100,		// ms a generation, while it runs
	Bg	= 0xff14110f,
	Dead	= 0xff221d1a,
	Ink	= 0xffe8dccb,
	Dim	= 0xff8a7b6a,
};

struct cell {
	uint	alive : 1;
	uint	next : 1;	// what it will be
	uint	age : 6;	// generations lived, up to 63
};

struct cell grid[Rows][Cols];
int gen, running;
u32 ages[] = {0xff8ee06a, 0xffb4e06a, 0xffe0d26a, 0xffe0a46a, 0xffe0786a, 0xffd25a96, 0xffa05ad2, 0xff6e64e0};
Font *font;
int size, ox, oy;	// a cell's size in pixels, and where the grid is in the window

int
count(void)
{
	int x, y, n;

	n = 0;
	for(y = 0; y < Rows; y++)
		for(x = 0; x < Cols; x++)
			n += grid[y][x].alive;
	return n;
}

void
set(int x, int y)
{
	grid[y][x].alive = 1;
	grid[y][x].age = 0;
}

// a glider, going down and to the right, and a blinker
void
begin(void)
{
	memset(grid, 0, sizeof grid);
	set(2, 1);
	set(3, 2);
	set(1, 3);
	set(2, 3);
	set(3, 3);
	set(20, 10);
	set(21, 10);
	set(22, 10);
	gen = 0;
}

int
neighbours(int x, int y)
{
	int dx, dy, n;

	n = 0;
	for(dy = -1; dy <= 1; dy++)
		for(dx = -1; dx <= 1; dx++)
			if(dx != 0 || dy != 0)
				n += grid[(y + dy + Rows) % Rows][(x + dx + Cols) % Cols].alive;
	return n;
}

void
step(void)
{
	struct cell *c;
	int x, y, n;

	for(y = 0; y < Rows; y++)
		for(x = 0; x < Cols; x++){
			n = neighbours(x, y);
			grid[y][x].next = n == 3 || (n == 2 && grid[y][x].alive);
		}
	for(y = 0; y < Rows; y++)
		for(x = 0; x < Cols; x++){
			c = &grid[y][x];
			if(c->alive && c->next)
				c->age = min(c->age + 1, 63);
			else
				c->age = 0;
			c->alive = c->next;
		}
	gen++;
}

// cells as large as the window lets them be, but at least 4 pixels; the words below
void
layout(Win *w)
{
	size = max(min(w->w / Cols, (w->h - font->height - 4) / Rows), 4);
	ox = max((w->w - Cols*size) / 2, 0);
	oy = 0;
}

void
draw(Win *w)
{
	struct cell c;
	char buf[64];
	char *keys;
	int x, y, n;

	imgfill(w->img, imgrect(w->img), Bg);
	for(y = 0; y < Rows; y++)
		for(x = 0; x < Cols; x++){
			c = grid[y][x];
			imgfill(w->img, rectat(ox + x*size, oy + y*size, size - 1, size - 1), c.alive ? ages[min(c.age, 7)] : Dead);
		}
	n = snprint(buf, sizeof buf, "generation %d, %d alive", gen, count());
	y = oy + Rows*size + 2;
	imgtext(w->img, ox + 2, y, font, Ink, buf, n);
	keys = running ? "space stops" : "space n c q";
	imgtext(w->img, ox + Cols*size - fontwidth(font, keys, -1) - 2, y, font, Dim, keys, -1);
	winflush(w, imgrect(w->img));
}

void
main()
{
	Win *w;
	Event e;
	int x, y, last, done;

	font = fontopen(nil);
	if(font == nil)
		sysfatal("no font: %r");
	w = winopen("life", Cols*10, Rows*10 + font->height + 4);
	if(w == nil)
		sysfatal("no window: %r");
	begin();
	layout(w);
	draw(w);
	last = 0;
	done = 0;
	while(!done){
		if(!winevent(w, &e, running ? Tick : -1)){
			step();
			draw(w);
			continue;
		}
		switch(e.type){
		case Egone:
			done = 1;
			break;
		case Eresize:
			layout(w);
			draw(w);
			break;
		case Emouse:
			if((e.buttons & 1) && !(last & 1) && e.x >= ox && e.y >= oy){
				x = (e.x - ox) / size;
				y = (e.y - oy) / size;
				if(x < Cols && y < Rows){
					grid[y][x].alive = !grid[y][x].alive;
					grid[y][x].age = 0;
					draw(w);
				}
			}
			last = e.buttons;
			break;
		case Ekey:
			if(!e.down)
				break;
			switch(e.key){
			case ' ':
				running = !running;
				draw(w);
				break;
			case 'n':
				step();
				draw(w);
				break;
			case 'c':
				memset(grid, 0, sizeof grid);
				gen = 0;
				running = 0;
				draw(w);
				break;
			case 'q':
			case Kdel:
				done = 1;
				break;
			}
			break;
		}
	}
	print("generation %d, %d alive\n", gen, count());
	winclose(w);
	exits(nil);
}
