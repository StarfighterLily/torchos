/*
 * bio.h: buffered input and output (docs/userland.md, "Libraries"),
 * Plan 9's libbio in shape. A Biobuf reads or writes one file through a
 * buffer of its own; Brdline hands back a line in the buffer itself,
 * Brdstr one the caller frees.
 */

enum {
	Bsize	= 8192,
	Bungetsize = UTFmax,	/* room kept before the data for Bungetc and Bungetrune */
	Beof	= -1,
	Bbad	= -2,
};

typedef struct Biobuf Biobuf;
struct Biobuf {
	int	fd;
	int	mode;		/* OREAD or OWRITE */
	int	flag;		/* opened by Bopen, so Bterm closes it and frees the Biobuf */
	int	eof;		/* reading: the file has ended; -1 if by an error (%r) */
	int	runesize;	/* of the last Bgetrune, for Bungetrune */
	int	rdline;		/* the length of the last line Brdline looked at */
	uchar	*lo;		/* reading: how far back Bungetc may go */
	uchar	*p;		/* reading: the next byte; writing: the next free byte */
	uchar	*e;		/* reading: the end of the data; writing: the end of the buffer */
	vlong	off;		/* reading: the file offset at e; writing: of the buffer's start */
	uchar	b[Bungetsize + Bsize];
};

int	Binit(Biobuf*, int, int);
Biobuf*	Bopen(char*, int);
Biobuf*	Bfdopen(int, int);
int	Bterm(Biobuf*);
int	Bfildes(Biobuf*);
int	Bflush(Biobuf*);
int	Bgetc(Biobuf*);
int	Bungetc(Biobuf*);
long	Bgetrune(Biobuf*);
int	Bungetrune(Biobuf*);
int	Bputc(Biobuf*, int);
int	Bputrune(Biobuf*, long);
long	Bread(Biobuf*, void*, long);
long	Bwrite(Biobuf*, void*, long);
char*	Brdline(Biobuf*, int);
char*	Brdstr(Biobuf*, int, int);
int	Blinelen(Biobuf*);
vlong	Boffset(Biobuf*);
int	Bprint(Biobuf*, const char*, ...) __attribute__((format(printf, 2, 3)));
int	Bvprint(Biobuf*, const char*, va_list);
