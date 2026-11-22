/*
 * fcall.h: 9P2000 messages, unpacked (docs/files.md, "File servers"),
 * as Plan 9's <fcall.h>. convM2S unpacks a message in place: its strings
 * and data point into the buffer, which must outlive the Fcall. convS2M
 * packs one; both return the message's size, or 0 if it's malformed or
 * doesn't fit.
 */

enum {
	Tversion = 100, Rversion,
	Tauth = 102, Rauth,
	Tattach = 104, Rattach,
	Terror = 106, Rerror,	/* there is no Terror */
	Tflush = 108, Rflush,
	Twalk = 110, Rwalk,
	Topen = 112, Ropen,
	Tcreate = 114, Rcreate,
	Tread = 116, Rread,
	Twrite = 118, Rwrite,
	Tclunk = 120, Rclunk,
	Tremove = 122, Rremove,
	Tstat = 124, Rstat,
	Twstat = 126, Rwstat,
	Tmax,

	NOTAG	= 0xFFFF,
	MAXWELEM = 16,		/* names in one walk */
	IOHDRSZ	= 24,		/* what msize leaves for a read's or write's header */
};

#define NOFID	0xFFFFFFFFU

typedef struct Fcall Fcall;
struct Fcall {
	uchar	type;
	u32	fid;
	u16	tag;
	union {
		struct {
			u32	msize;		/* Tversion, Rversion */
			char	*version;	/* Tversion, Rversion */
		};
		struct {
			u16	oldtag;		/* Tflush */
		};
		struct {
			char	*ename;		/* Rerror */
		};
		struct {
			Qid	qid;		/* Rattach, Ropen, Rcreate */
			u32	iounit;		/* Ropen, Rcreate */
		};
		struct {
			Qid	aqid;		/* Rauth */
		};
		struct {
			u32	afid;		/* Tauth, Tattach */
			char	*uname;		/* Tauth, Tattach */
			char	*aname;		/* Tauth, Tattach */
		};
		struct {
			u32	perm;		/* Tcreate */
			char	*name;		/* Tcreate */
			uchar	mode;		/* Tcreate, Topen */
		};
		struct {
			u32	newfid;		/* Twalk */
			u16	nwname;		/* Twalk */
			char	*wname[MAXWELEM];	/* Twalk */
		};
		struct {
			u16	nwqid;		/* Rwalk */
			Qid	wqid[MAXWELEM];	/* Rwalk */
		};
		struct {
			vlong	offset;		/* Tread, Twrite */
			u32	count;		/* Tread, Twrite, Rread, Rwrite */
			char	*data;		/* Twrite, Rread */
		};
		struct {
			u16	nstat;		/* Twstat, Rstat */
			uchar	*stat;		/* Twstat, Rstat */
		};
	};
};

uint	convM2S(uchar*, uint, Fcall*);
uint	convS2M(Fcall*, uchar*, uint);
uint	sizeS2M(Fcall*);
int	read9pmsg(int, void*, uint);	/* one whole message: its size, 0 at end of file, -1 on error */
