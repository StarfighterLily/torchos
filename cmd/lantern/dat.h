/*
 * dat.h: Lantern, the window system (docs/graphics.md, "Lantern"), Plan
 * 9's rio in shape. Four processes share its memory: fs.c's answers the
 * windows' files, input.c's two read the keyboard and the mouse, and
 * main.c's paints what has changed (draw.c). All of it is under one lock,
 * lib9p's: the painter and the input processes take it to do anything.
 * A fifth, which shares nothing, starts the windows' programs (spawn, in
 * main.c): it's small, so copying it is quick, and it has none of the
 * files and segments the others have.
 *
 * The painter alone has the screen and the graphical windows' pixels
 * attached: an attached segment is its process's.
 */

typedef struct Text Text;
typedef struct Window Window;
typedef struct Rq Rq;

enum {
	Border	= 4,		/* a window's frame, and the title within it */
	Title	= 22,
	Corner	= 18,		/* this near the end of an edge is the corner */
	Scroll	= 12,		/* a text window's scroll bar */
	Pad	= 4,		/* between it, the edges and the text */
	Minw	= 100,		/* a window's least, inside */
	Minh	= 40,
	Maxside	= 8192,
	Defcols	= 80,		/* a text window that isn't told */
	Defrows	= 25,

	Maxwin	= 64,
	Maxgraphic = 20,	/* windows with pixels of a program's: a process can have 24 segments attached, and one resized has two for a moment */
	Maxdamage = 32,
	Nlabel	= 64,
	Nkbdq	= 256,		/* kbd's lines waiting for a window */
	Nkbdl	= 32,		/* the longest */
	Nmouseq	= 64,
	Nraw	= 1024,
	Nhist	= 500,
	Nshot	= 16384,	/* what a ctl file's read gives */

	Maxrunes = 400*1000,	/* a window's text: past it, the oldest goes, down to: */
	Keeprunes = 300*1000,
	Maxtyped = 64*1024,	/* of it, typed and not read yet */
	Maxsnarf = 1<<20,

	/* Text.shown: a cell's rune, and: */
	Csel	= 1<<24,	/* selected */
	Ccaret	= 1<<25,
	Cdim	= 1<<26,	/* the caret of a window that isn't current */
	Crune	= 0x1fffff,
	Ccovered = Crune,	/* for a rune: the second cell of the wide one before it */
};

/* colours: ash and soot, and embers for what's current */
enum {
	Cdesk	= 0xff2b2622,
	Cbg	= 0xff14110f,
	Cfg	= 0xffe8dccb,
	Cselbg	= 0xff5c4a35,
	Ccur	= 0xffc8641e,
	Ccurtext = 0xff14110f,
	Cother	= 0xff463d36,
	Cothertext = 0xffb8aa98,
	Cbar	= 0xff221d1a,
	Cthumb	= 0xff6e5f50,
	Cmenu	= 0xff221d1a,
	Cmenusel = 0xffc8641e,
	Coutline = 0xffc8641e,
};

/* a text window's text */
struct Text {
	Rune	*r;
	int	nr, ar;
	int	q0, q1;		/* selected; when they're the same, the caret */
	int	qh;		/* output goes here: what's after it is typed, and waits to be read */
	int	org;		/* what's at the top left */
	int	follow;		/* keep the end in sight */
	int	cr;		/* output's last was a \r */
	char	part[UTFmax];	/* output's last, not a whole rune yet */
	int	npart;
	int	cols, rows;
	u32	*shown;		/* what each cell shows; nil: all of it to be drawn */
	int	thumb0, thumb1;	/* what the scroll bar shows */
	int	dirty;

	Rune	*hist[Nhist];	/* line i is hist[i % Nhist], for the last Nhist of nhist */
	int	hlen[Nhist];
	uint	nhist;
	uint	hcur;		/* the one shown; nhist is the line being typed */
	Rune	*draft;
	int	ndraft;
	Rune	*pat;		/* Ctrl+R */
	int	npat;
	int	searching;
	uint	shist;
};

/* requests waiting, oldest first */
struct Rq {
	Req	*first, *last;
};

struct Window {
	int	id;
	int	ref;		/* fids on it, and the stack's */
	Rect	r;		/* on the screen, frame and all */
	int	w, h;		/* inside */
	char	label[Nlabel];
	int	hidden;
	int	gone;		/* deleted: what's left is what fids hold */
	int	pid;		/* its first process, in a note group of its own */
	Text	t;
	Image	*img;		/* what's inside, as it's shown: a text window's drawing, or the program's own pixels */

	int	graphic;	/* a program has asked for the pixels, till the last file open on image is closed */
	int	nimage;
	int	gen;
	char	seg[32];	/* their name in #g */
	int	newseg;		/* for the painter to attach */
	char	*segva;
	Window	*nextdead;

	int	ncons;		/* fids open on cons */
	int	nctl, nkbd, nmouse, nwait;
	int	raw, noecho, nohist;
	Rune	rawq[Nraw];	/* typed, not for showing: raw keys, or a line unechoed */
	int	nraw;
	Rune	secret[Nraw];	/* that line, as it's typed */
	int	nsecret;
	char	kbdq[Nkbdq][Nkbdl];
	uint	kr, kw;
	struct {
		int	x, y, b;
		u32	msec;
	} mouseq[Nmouseq];
	uint	mr, mw;
	char	changes[256];	/* for wait */
	int	help;		/* ctl's next read is of its commands */
	Rq	consr, kbdr, mouser, waitr;
	int	lastb;		/* buttons it was last told of */
};

/* main.c */
extern Srv fs;
extern Font *font;		/* the text's */
extern Font *uifont, *titlefont;	/* the menus' and the titles' */
extern Image *scr;		/* the screen, composed */
extern int quitting;
extern uvlong npaint, nspaint;	/* times the screen's been painted, and the nanoseconds it took */
extern Window *dead;		/* for the painter to free */
void	wakepaint(void);
int	spawn(int id, char *cmd);	/* a program in window id: its pid, or -1 */
u32	msec(void);

/* fs.c */
void	fsinit(void);
void	reply(Rq*, char *data, long n);	/* answer the oldest request with this */
void	replyerr(Rq*, char *err);	/* and all of them with an error; nil: the end of the file */
void	queuereq(Rq*, Req*);

/* window.c */
extern Window *stack[Maxwin];	/* bottom to top */
extern int nstack;
extern Window *current;
Window*	winnew(Rect inside, char *cmd, int hide);	/* nil with the error string; an empty rectangle: a place is found */
void	windelete(Window*);
void	winput(Window*);	/* a reference goes */
Window*	winbyid(int id);
Window*	winat(int x, int y);
void	wintop(Window*);
void	winbottom(Window*);
void	wincurrent(Window*);
void	winhide(Window*, int);
void	winmove(Window*, int x, int y);
int	winresize(Window*, int w, int h);	/* inside; -1 with the error string */
Rect	frame(int x, int y, int w, int h);	/* the window with its corner there, w by h inside */
Rect	inside(Window*);
void	winimage(Window*, char *buf, int n);	/* what image reads: the pixels are the program's from now on; or "", with the error string */
void	wintext(Window*);			/* and they aren't any more */
void	winchanged(Window*, const char*, ...);	/* for wait */
void	winmouse(Window*, int x, int y, int b);
void	winkbd(Window*, char *line);
void	consread(Window*);	/* answer what can be answered */
void	mouseread(Window*);
void	kbdread(Window*);
void	waitread(Window*);
void	wininterrupt(Window*);
void	setlabel(Window*, char*);

/* text.c */
extern Rune *snarf;
extern int nsnarf;
void	textsize(Window*);
void	textfree(Text*);
void	textoutput(Window*, char*, int);
void	textkey(Window*, Rune, int shift);
void	textdraw(Window*);	/* the painter's */
void	textdamage(Text*);
int	textinput(Text*, char *buf, int n, int *eof);	/* typed and ready to be read: how many bytes, -1 for none yet */
char*	textutf(Text*, long *n);
int	textat(Window*, int x, int y);	/* the place in the text nearest there, inside the window */
void	textselect(Window*, int q0, int q1);
void	textword(Window*, int q);
void	textscroll(Window*, int rows);
void	textscrollto(Window*, int part, int whole);
void	textcut(Window*);
void	textsnarf(Window*);
void	textpaste(Window*);
void	textsend(Window*);
int	setsnarf(Rune*, int);

/* draw.c */
extern Rect menurect;		/* empty: there isn't one */
extern Rect outline;
void	damage(Rect);
void	drawinit(void);
int	compose(void);		/* what's damaged, onto the screen: 1 if anything was */
void	setcursor(int);
void	movecursor(int x, int y);
extern char **menuitems;
extern int menusel, nmenu;
enum {
	Curarrow,
	Curcross,
	Curtarget,
};

/* input.c */
void	kbdproc(void);
void	mouseproc(void);
void	kbdevent(char *line);
void	mouseevent(int x, int y, int b);
extern int mousex, mousey;
void	inputgone(Window*);	/* it's being deleted: let go of it */
