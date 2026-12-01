#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>
#include <usb.h>

/*
 * usb/disk: the driver of a USB disk (usb(4)), run by usb/start: a stick, or
 * a card reader with a card in it (Universal Serial Bus Mass Storage Class,
 * Bulk-Only Transport 1.0; its SCSI commands are SBC-3's and SPC-4's).
 *
 *	usb/disk device interface
 *
 * It serves one file, data, by 9P, and has the kernel make a disk of it: #S's sdU0,
 * or the first number that's free, until it's unplugged. Reads and
 * writes are whole sectors, which is all #S makes, and one at a time.
 *
 * Only the first unit is driven, of a device that has several.
 */

enum {
	/* Bulk-Only Transport, 5.1 and 5.2 */
	Cbwlen	= 31,
	Cswlen	= 13,
	Cbwsig	= 0x43425355,
	Cswsig	= 0x53425355,
	Reset	= 0xff,		/* 3.1 */

	Testready = 0x00,
	Sense	= 0x03,
	Inquiry	= 0x12,
	Modesense = 0x1a,
	Readcap	= 0x25,
	Read10	= 0x28,
	Write10	= 0x2a,
	Syncache = 0x35,
	Read16	= 0x88,
	Write16	= 0x8a,
	Syncache16 = 0x91,
	Servact16 = 0x9e,	/* READ CAPACITY (16) is one */

	Unitattn = 6,		/* sense keys: it has been reset, or its card changed */
	Illegal	= 5,
	Notready = 2,

	Maxio	= 64*1024,
	Cmdms	= 20000,
	Readytries = 50,
	Readyms	= 200,
	Qroot	= 0,
	Qdata	= 1,
};

static Usb *d;
static int ifno;
static Uepdesc ein, eout;
static int fin, fout;
static u32 tag;
static u32 secsize;
static uvlong nsect;
static int rdonly;
static int nocache;		/* it doesn't know SYNCHRONIZE CACHE */
static uchar *bounce;		/* Maxio, and a packet */
static char model[64];
static int skey;		/* the last command's sense key */

static void
put4(uchar *p, u32 v)
{
	p[0] = v;
	p[1] = v>>8;
	p[2] = v>>16;
	p[3] = v>>24;
}

static void
bput(uchar *p, int n, uvlong v)
{
	while(--n >= 0){
		p[n] = v;
		v >>= 8;
	}
}

static u32
bget4(uchar *p)
{
	return (u32)p[0]<<24 | p[1]<<16 | p[2]<<8 | p[3];
}

static u32
get4(uchar *p)
{
	return p[0] | p[1]<<8 | p[2]<<16 | (u32)p[3]<<24;
}

/* does the last error say s? */
static int
failed(char *s)
{
	char err[ERRMAX];

	snprint(err, sizeof err, "%r");
	return strcmp(err, s) == 0;
}

/* 5.3.4: the transport begun again */
static void
recover(void)
{
	usbput(d, Rclass|Riface, Reset, 0, ifno, nil, 0);
	usbunhalt(d, &ein);
	usbunhalt(d, &eout);
}

/* the status of command t, 13 bytes: 0 done, 1 failed, 2 the two sides disagree; -1 */
static int
csw(u32 t, u32 *left)
{
	uchar b[1024];
	long n;

	n = read(fin, b, sizeof b);
	if(n < 0 && failed("endpoint stalled")){
		usbunhalt(d, &ein);
		n = read(fin, b, sizeof b);
	}
	if(n == 0)
		n = read(fin, b, sizeof b);	/* the data may have ended with a packet of nothing */
	if(n != Cswlen || get4(b) != Cswsig || get4(b+4) != t){
		if(n >= 0)
			werrstr("bad status");
		return -1;
	}
	*left = get4(b+8);
	return b[12];
}

/* a command and n bytes of its data, to or from buf: how many moved; -1, the transport in order again; its sense isn't asked for */
static long
bot(uchar *cdb, int ncdb, uchar *buf, long n, int in)
{
	uchar cbw[Cbwlen];
	u32 left, t;
	long k, want;
	int st;

	t = ++tag;
	memset(cbw, 0, sizeof cbw);
	put4(cbw, Cbwsig);
	put4(cbw+4, t);
	put4(cbw+8, n);
	cbw[12] = in ? 0x80 : 0;
	cbw[14] = ncdb;
	memmove(cbw+15, cdb, ncdb);
	if(write(fout, cbw, sizeof cbw) != sizeof cbw){
		recover();
		return -1;
	}
	k = 0;
	if(n > 0 && in){
		/* whole packets are asked for, and what's beyond n isn't to come */
		want = (n + ein.mps - 1) / ein.mps * ein.mps;
		k = read(fin, buf, want);
	}else if(n > 0)
		k = write(fout, buf, n);
	if(k < 0){
		if(!failed("endpoint stalled")){
			recover();
			return -1;
		}
		usbunhalt(d, in ? &ein : &eout);	/* it has no more to say, or wants no more: the status says why */
		k = 0;
	}
	st = csw(t, &left);
	if(st < 0 || st > 1 || left > (u32)n){
		if(st >= 0)
			werrstr("the disk lost its place");
		recover();
		return -1;
	}
	if(st == 1){
		werrstr("command failed");
		return -1;
	}
	if(in)
		return k < n ? k : n;
	return n - left;
}

/* a command: as bot, but one that fails has its sense asked for, for the error; and the time it's given */
static long
scsi(uchar *cdb, int ncdb, uchar *buf, long n, int in)
{
	static char *keys[] = {
		"no sense", "recovered", "not ready", "medium error", "hardware error", "illegal request", "unit attention",
		"write protected", "blank", "its maker's", "aborted", "aborted", "equal", "overflow", "miscompare", "reserved",
	};
	uchar c[6], s[512];
	long k;

	skey = 0;
	alarm(Cmdms);
	k = bot(cdb, ncdb, buf, n, in);
	if(k < 0 && failed("command failed")){
		memset(c, 0, sizeof c);
		c[0] = Sense;
		c[4] = 18;
		memset(s, 0, sizeof s);
		if(bot(c, sizeof c, s, 18, 1) >= 3){
			skey = s[2] & 15;
			werrstr("%s", keys[skey]);
		}else
			werrstr("command failed");
	}
	alarm(0);
	return k;
}

static int
simple(int op)
{
	uchar c[6];

	memset(c, 0, sizeof c);
	c[0] = op;
	return scsi(c, sizeof c, nil, 0, 0) < 0 ? -1 : 0;
}

/* text a device gave, blanks at its ends gone */
static char*
text(char *to, uchar *p, int n)
{
	char *s;

	s = to;
	for(; n > 0; n--, p++)
		if((*p > ' ' && *p < 0x7f && *p != '\'') || (*p == ' ' && s > to && s[-1] != ' '))
			*s++ = *p;
	while(s > to && s[-1] == ' ')
		s--;
	*s = 0;
	return s;
}

static int
capacity(void)
{
	uchar c[16], b[1024];
	u32 last;

	memset(c, 0, sizeof c);
	c[0] = Readcap;
	if(scsi(c, 10, b, 8, 1) != 8)
		return -1;
	last = bget4(b);
	secsize = bget4(b+4);
	nsect = (uvlong)last + 1;
	if(last == ~0U){
		memset(c, 0, sizeof c);
		c[0] = Servact16;
		c[1] = 0x10;
		bput(c+10, 4, 32);
		if(scsi(c, 16, b, 32, 1) < 12)
			return -1;
		nsect = ((uvlong)bget4(b)<<32 | bget4(b+4)) + 1;
		secsize = bget4(b+8);
	}
	if(secsize < 512 || secsize > 4096 || (secsize & (secsize - 1)) != 0 || nsect > ~0ULL>>13){
		werrstr("%llu sectors of %u bytes", nsect, secsize);
		return -1;
	}
	return 0;
}

static void
identify(void)
{
	uchar c[6], b[1024];
	char *e;
	int i;

	memset(c, 0, sizeof c);
	c[0] = Inquiry;
	c[4] = 36;
	memset(b, 0, sizeof b);
	if(scsi(c, sizeof c, b, 36, 1) < 36)
		usbdied();
	if((b[0] & 0x1f) != 0)
		exits(nil);		/* a CD drive, or something else that isn't a disk */
	e = text(model, b+8, 8);
	if(e > model)
		*e++ = ' ';
	text(e, b+16, 16);
	for(i = 0; simple(Testready) < 0; i++){
		if(failed("i/o on hungup channel"))
			usbdied();
		if(i == Readytries)
			usbdied();
		if(skey == Notready && i > 5)
			sysfatal("%s: no medium", model);
		sleep(Readyms);
	}
	if(capacity() < 0)
		usbdied();
	/* a disk that doesn't say is asked by being written to */
	memset(c, 0, sizeof c);
	c[0] = Modesense;
	c[2] = 0x3f;
	c[4] = 192;
	memset(b, 0, sizeof b);
	if(scsi(c, sizeof c, b, 192, 1) >= 4)
		rdonly = b[2]>>7;
}

static int
rw(int write, uchar *buf, uvlong sec, long n)
{
	uchar c[16];
	int len;

	memset(c, 0, sizeof c);
	if(sec + n <= ~0U){
		len = 10;
		c[0] = write ? Write10 : Read10;
		bput(c+2, 4, sec);
		bput(c+7, 2, n);
	}else{
		len = 16;
		c[0] = write ? Write16 : Read16;
		bput(c+2, 8, sec);
		bput(c+10, 4, n);
	}
	for(int i = 0; i < 3; i++){
		if(scsi(c, len, buf, n * secsize, !write) == n * (long)secsize)
			return 0;
		if(skey != Unitattn)
			break;		/* else it was reset, and has said so */
	}
	if(skey == 0 && failed(""))
		werrstr("i/o error");
	return -1;
}

static int
flush(void)
{
	uchar c[10];

	if(nocache)
		return 0;
	memset(c, 0, sizeof c);
	c[0] = Syncache;
	if(scsi(c, sizeof c, nil, 0, 0) < 0){
		if(skey != Illegal)
			return -1;
		nocache = 1;		/* it has none to speak of */
	}
	return 0;
}

static char err[ERRMAX];

static char*
lasterr(void)
{
	snprint(err, sizeof err, "%r");
	return err;
}

static void
fill(Dir *dir, u64 path)
{
	memset(dir, 0, sizeof *dir);
	dir->qid.path = path;
	dir->qid.type = path == Qroot ? QTDIR : QTFILE;
	dir->mode = path == Qroot ? DMDIR|0555 : rdonly ? 0444 : 0666;
	dir->length = path == Qroot ? 0 : nsect * secsize;
	dir->name = path == Qroot ? "/" : "data";
	dir->uid = dir->gid = dir->muid = "torch";
}

static void
fsattach(Req *r)
{
	r->ofcall.qid.path = Qroot;
	r->ofcall.qid.type = QTDIR;
	respond(r, nil);
}

static char*
fswalk1(Fid *f, char *name, Qid *qid)
{
	if(strcmp(name, "..") == 0)
		qid->path = Qroot;
	else if(f->qid.path == Qroot && strcmp(name, "data") == 0)
		qid->path = Qdata;
	else
		return "file does not exist";
	qid->type = qid->path == Qroot ? QTDIR : QTFILE;
	return nil;
}

static int
gen(int n, Dir *dir, void *aux)
{
	USED(aux);
	if(n > 0)
		return -1;
	fill(dir, Qdata);
	return 0;
}

static void
fsrw(Req *r)
{
	long n;
	vlong off;
	int write;

	if(r->fid->qid.path == Qroot){
		dirread9p(r, gen, nil);
		return;
	}
	write = r->ifcall.type == Twrite;
	n = r->ifcall.count;
	off = r->ifcall.offset;
	if(off >= (vlong)(nsect * secsize))
		n = 0;
	else if((uvlong)n > nsect * secsize - off)
		n = nsect * secsize - off;
	if(off % secsize != 0 || n % secsize != 0 || n > Maxio){
		respond(r, "not whole sectors");
		return;
	}
	if(n > 0 && write){
		memmove(bounce, r->ifcall.data, n);
		if(rw(1, bounce, off / secsize, n / secsize) < 0){
			respond(r, lasterr());
			return;
		}
	}else if(n > 0){
		if(rw(0, bounce, off / secsize, n / secsize) < 0){
			respond(r, lasterr());
			return;
		}
		memmove(r->ofcall.data, bounce, n);
	}
	r->ofcall.count = n;
	respond(r, nil);
}

static void
fsstat(Req *r)
{
	fill(&r->d, r->fid->qid.path);
	respond(r, nil);
}

/* fsync, or refused */
static void
fswstat(Req *r)
{
	if(r->d.length != ~0LL || r->d.mode != ~0U || r->d.mtime != ~0U || r->d.name[0] != 0)
		respond(r, "permission denied");
	else
		respond(r, flush() < 0 ? lasterr() : nil);
}

static Srv fs = {
	.attach = fsattach,
	.walk1 = fswalk1,
	.read = fsrw,
	.write = fsrw,
	.stat = fsstat,
	.wstat = fswstat,
};

static void
ignore(void *u, char *msg)
{
	USED(u);
	noted(strcmp(msg, "alarm") == 0 ? NCONT : NDFLT);
}

static int
sdctl(char *cmd)
{
	int fd, n, r;

	if((fd = open("/dev/sdctl", OWRITE)) < 0)
		return -1;
	n = strlen(cmd);
	r = write(fd, cmd, n) == n ? 0 : -1;
	close(fd);
	return r;
}

void
main(int argc, char *argv[])
{
	char name[16], cmd[128], c;
	Uifdesc f;
	int p[2], i, w, pid;

	ARGBEGIN{
	default:
		argc = 0;
	}ARGEND
	if(argc != 2){
		fprint(2, "usage: usb/disk device interface\n");
		exits("usage");
	}
	notify(ignore);
	ifno = atoi(argv[1]);
	if((d = usbopen(argv[0])) == nil)
		usbdied();
	if((w = usbwait(argv[0])) < 0)
		usbdied();
	if(usbif(d, ifno, 0, &f) < 0 || usbfindep(&f, Epbulk, 1, &ein) < 0 || usbfindep(&f, Epbulk, 0, &eout) < 0)
		sysfatal("not a disk");
	if((fin = usbepopen(d, &ein)) < 0 || (fout = usbepopen(d, &eout)) < 0)
		usbdied();
	if((bounce = malloc(Maxio + 1024)) == nil)
		usbdied();
	identify();

	/* the file, in a namespace of its own, where the kernel finds it by name */
	rfork(RFNAMEG|RFNOTEG);
	if(pipe(p) < 0)
		usbdied();
	switch(pid = rfork(RFPROC|RFFDG)){
	case -1:
		usbdied();
	case 0:
		close(p[0]);
		fs.infd = fs.outfd = p[1];
		srv(&fs);
		exits(nil);
	}
	close(p[1]);
	close(fin);
	close(fout);
	if(mount(p[0], -1, "/n", MREPL, "") < 0)
		sysfatal("mount: %r");
	close(p[0]);
	for(i = 0; ; i++){
		snprint(name, sizeof name, "sdU%d", i);
		snprint(cmd, sizeof cmd, "attach %s /n/data %u '%s'", name, secsize, model);
		if(sdctl(cmd) == 0)
			break;
		if(i == 16)
			usbdied();
	}
	while(read(w, &c, 1) < 0)
		;
	snprint(cmd, sizeof cmd, "detach %s", name);
	sdctl(cmd);
	postnote(PNPROC, pid, "kill");
	exits(nil);
}
