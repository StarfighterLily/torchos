/*
 * 9p.h: writing 9P2000 file servers (docs/userland.md, "Libraries"), Plan
 * 9's lib9p in shape. A server fills in a Srv with the operations it
 * has and calls srv (or postmountsrv, which starts it in a process of its
 * own, posted in /srv and mounted). The library reads the requests,
 * keeps the fids and tags, checks what 9P says must hold (a fid open
 * before it's read, a directory read from where the last read ended...),
 * and calls the operation with a Req. The operation answers with
 * respond(r, nil) or respond(r, "error"), now or later: a request may
 * wait for something else to happen while the server goes on reading.
 *
 * A flushed request is answered as usual, or by the server's flush
 * operation; Rflush follows its answer, as 9P requires.
 *
 * What may take a while (a read of something that waits) goes to another
 * process: srvwork(r, f) has f(r, err) called in one, sharing this one's
 * memory, and its result (nil, or an error, which may be put in err) responded
 * with; the server goes on meanwhile. Operations are called holding the
 * server's lock, f without it: what f shares with them it holds
 * srvlock(s) to touch. A fid stays while a request for it is unanswered.
 * A flush of a request being worked on posts its process the note
 * "flush", which interrupts what it waits in.
 *
 * Needs <u.h>, <libc.h> and <fcall.h> first.
 */

typedef struct Srv Srv;
typedef struct Req Req;
typedef struct Fid Fid;
typedef struct Work Work;

struct Fid {
	u32	fid;
	int	omode;		/* -1 until opened */
	Qid	qid;
	void	*aux;		/* the server's */

	/* the library's */
	Fid	*next;
	int	ref;		/* the table's, and each request's for it */
	vlong	diroffset;	/* where the next directory read must start */
	long	dirindex;	/* and the entry it starts at */
};

struct Req {
	u32	tag;
	Fcall	ifcall;		/* the request */
	Fcall	ofcall;		/* the answer, as the operation fills it in */
	Fid	*fid;
	Fid	*newfid;	/* walk's and attach's */
	Dir	d;		/* stat's answer; wstat's request, unpacked */
	Req	*oldreq;	/* flush's: the request it flushes */
	Srv	*srv;
	void	*aux;		/* the server's */

	/* the library's */
	Req	*next;
	Req	*flush[8];	/* flushes waiting for this one's answer */
	int	nflush;
	uchar	*buf;		/* the request as read: ifcall's strings point here */
	char	*rbuf;		/* a read's answer goes here: ofcall.data */
	char	*strs;		/* wstat's strings */
	int	responded;
	Work	*work;		/* who's at it, if srvwork was called */
};

/* an entry of a directory, for dirread9p: 0 and *d filled in, or -1 past the end */
typedef int Dirgen(int n, Dir *d, void *aux);

struct Srv {
	void	(*attach)(Req*);
	char*	(*walk1)(Fid *fid, char *name, Qid *qid);	/* nil, having moved fid; or an error */
	char*	(*clone)(Fid *old, Fid *new);		/* new->aux from old's; nil or an error */
	void	(*open)(Req*);
	void	(*create)(Req*);
	void	(*read)(Req*);
	void	(*write)(Req*);
	void	(*remove)(Req*);
	void	(*flush)(Req*);
	void	(*stat)(Req*);
	void	(*wstat)(Req*);
	void	(*destroyfid)(Fid*);
	void	(*start)(Srv*);		/* postmountsrv's: first thing in the new process */
	void	(*end)(Srv*);

	int	infd;
	int	outfd;
	u32	msize;		/* 0 for the library's choice */
	char	**notes;	/* nil-ended: notes srv's processes, workers too, take and carry on; any other ends them */
	void	*aux;

	/* the library's */
	Fid	*fids;
	Req	*reqs;		/* answered not yet */
	int	nfid;
	Lock	lk;
	Work	*works;		/* processes srvwork has made */
	Work	*idle;		/* those with nothing to do */
	int	nwork;		/* processes */
};

void	srv(Srv*);		/* until the connection ends */
void	postmountsrv(Srv*, char *name, char *mtpt, int flag);	/* srv in a new process: posted as /srv/name, mounted at mtpt (either may be nil) */
void	respond(Req*, char *err);
void	srvwork(Req*, char *(*f)(Req*, char *err));
void	srvlock(Srv*);
void	srvunlock(Srv*);
void	readstr(Req*, char*);	/* the answer to a read of a file holding the string */
void	readbuf(Req*, void*, long);
void	dirread9p(Req*, Dirgen*, void*);	/* the answer to a read of a directory: entries from gen */
char*	estrdup9p(char*);	/* strdup, or the end of the server */
void*	emalloc9p(usize);	/* zeroed malloc, or the end of the server */
