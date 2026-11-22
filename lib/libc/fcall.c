#include <u.h>
#include <libc.h>
#include <fcall.h>

/*
 * fcall.c: packing and unpacking 9P2000 messages (fcall.h), Plan 9's
 * convM2S and convS2M. Fields are little-endian; a string is a 2-byte
 * count and its bytes. convM2S makes each string a C string where it lies,
 * moving it down over its count to make room for the 0, so nothing is
 * allocated and a malformed message is found before anything is used.
 */

static uchar*
gv(uchar *p, uchar *e, int n, u64 *v)
{
	if(p == nil || p + n > e)
		return nil;
	*v = 0;
	for(int i = n-1; i >= 0; i--)
		*v = *v << 8 | p[i];
	return p + n;
}

static uchar*
gs(uchar *p, uchar *e, char **s)
{
	u64 n;

	if((p = gv(p, e, 2, &n)) == nil || p + n > e)
		return nil;
	memmove(p - 1, p, n);	/* over the count's second byte */
	p[n - 1] = 0;
	*s = (char*)p - 1;
	return p + n;
}

static uchar*
gq(uchar *p, uchar *e, Qid *q)
{
	u64 v;

	if((p = gv(p, e, 1, &v)) == nil)
		return nil;
	q->type = v;
	if((p = gv(p, e, 4, &v)) == nil)
		return nil;
	q->vers = v;
	if((p = gv(p, e, 8, &v)) == nil)
		return nil;
	q->path = v;
	return p;
}

uint
convM2S(uchar *ap, uint nap, Fcall *f)
{
	uchar *p, *e;
	u64 v, size;

	e = ap + nap;
	p = gv(ap, e, 4, &size);
	if(p == nil || size != nap || nap < 7)
		return 0;
	p = gv(p, e, 1, &v);
	f->type = v;
	p = gv(p, e, 2, &v);
	f->tag = v;
	switch(f->type){
	default:
		return 0;
	case Tversion:
	case Rversion:
		p = gv(p, e, 4, &v);
		f->msize = v;
		p = gs(p, e, &f->version);
		break;
	case Tflush:
		p = gv(p, e, 2, &v);
		f->oldtag = v;
		break;
	case Tauth:
	case Tattach:
		p = gv(p, e, 4, &v);
		f->fid = v;
		if(f->type == Tattach){
			p = gv(p, e, 4, &v);
			f->afid = v;
		}else{
			f->afid = f->fid;
			f->fid = NOFID;
		}
		p = gs(p, e, &f->uname);
		p = gs(p, e, &f->aname);
		break;
	case Twalk:
		p = gv(p, e, 4, &v);
		f->fid = v;
		p = gv(p, e, 4, &v);
		f->newfid = v;
		p = gv(p, e, 2, &v);
		f->nwname = v;
		if(p == nil || f->nwname > MAXWELEM)
			return 0;
		for(int i = 0; i < f->nwname; i++)
			p = gs(p, e, &f->wname[i]);
		break;
	case Topen:
		p = gv(p, e, 4, &v);
		f->fid = v;
		p = gv(p, e, 1, &v);
		f->mode = v;
		break;
	case Tcreate:
		p = gv(p, e, 4, &v);
		f->fid = v;
		p = gs(p, e, &f->name);
		p = gv(p, e, 4, &v);
		f->perm = v;
		p = gv(p, e, 1, &v);
		f->mode = v;
		break;
	case Tread:
		p = gv(p, e, 4, &v);
		f->fid = v;
		p = gv(p, e, 8, &v);
		f->offset = v;
		p = gv(p, e, 4, &v);
		f->count = v;
		break;
	case Twrite:
		p = gv(p, e, 4, &v);
		f->fid = v;
		p = gv(p, e, 8, &v);
		f->offset = v;
		p = gv(p, e, 4, &v);
		f->count = v;
		if(p == nil || p + f->count > e)
			return 0;
		f->data = (char*)p;
		p += f->count;
		break;
	case Tclunk:
	case Tremove:
	case Tstat:
		p = gv(p, e, 4, &v);
		f->fid = v;
		break;
	case Twstat:
		p = gv(p, e, 4, &v);
		f->fid = v;
		/* fall through */
	case Rstat:
		p = gv(p, e, 2, &v);
		f->nstat = v;
		if(p == nil || p + f->nstat > e)
			return 0;
		f->stat = p;
		p += f->nstat;
		break;
	case Rerror:
		p = gs(p, e, &f->ename);
		break;
	case Rauth:
		p = gq(p, e, &f->aqid);
		break;
	case Rattach:
		p = gq(p, e, &f->qid);
		break;
	case Rwalk:
		p = gv(p, e, 2, &v);
		f->nwqid = v;
		if(p == nil || f->nwqid > MAXWELEM)
			return 0;
		for(int i = 0; i < f->nwqid; i++)
			p = gq(p, e, &f->wqid[i]);
		break;
	case Ropen:
	case Rcreate:
		p = gq(p, e, &f->qid);
		p = gv(p, e, 4, &v);
		f->iounit = v;
		break;
	case Rread:
		p = gv(p, e, 4, &v);
		f->count = v;
		if(p == nil || p + f->count > e)
			return 0;
		f->data = (char*)p;
		p += f->count;
		break;
	case Rwrite:
		p = gv(p, e, 4, &v);
		f->count = v;
		break;
	case Rflush:
	case Rclunk:
	case Rremove:
	case Rwstat:
		break;
	}
	if(p != e)
		return 0;	/* short, or something left over */
	return nap;
}

static usize
slen(char *s)
{
	return 2 + (s != nil ? strlen(s) : 0);
}

uint
sizeS2M(Fcall *f)
{
	usize n;

	n = 7;
	switch(f->type){
	default:
		return 0;
	case Tversion:
	case Rversion:
		n += 4 + slen(f->version);
		break;
	case Tflush:
		n += 2;
		break;
	case Tauth:
		n += 4 + slen(f->uname) + slen(f->aname);
		break;
	case Tattach:
		n += 4 + 4 + slen(f->uname) + slen(f->aname);
		break;
	case Twalk:
		if(f->nwname > MAXWELEM)
			return 0;
		n += 4 + 4 + 2;
		for(int i = 0; i < f->nwname; i++)
			n += slen(f->wname[i]);
		break;
	case Topen:
		n += 4 + 1;
		break;
	case Tcreate:
		n += 4 + slen(f->name) + 4 + 1;
		break;
	case Tread:
		n += 4 + 8 + 4;
		break;
	case Twrite:
		n += 4 + 8 + 4 + f->count;
		break;
	case Tclunk:
	case Tremove:
	case Tstat:
		n += 4;
		break;
	case Twstat:
		n += 4 + 2 + f->nstat;
		break;
	case Rstat:
		n += 2 + f->nstat;
		break;
	case Rerror:
		n += slen(f->ename);
		break;
	case Rauth:
	case Rattach:
		n += 13;
		break;
	case Rwalk:
		if(f->nwqid > MAXWELEM)
			return 0;
		n += 2 + 13*f->nwqid;
		break;
	case Ropen:
	case Rcreate:
		n += 13 + 4;
		break;
	case Rread:
		n += 4 + f->count;
		break;
	case Rwrite:
		n += 4;
		break;
	case Rflush:
	case Rclunk:
	case Rremove:
	case Rwstat:
		break;
	}
	if(n > 0xFFFFFFFF)
		return 0;
	return n;
}

static uchar*
pv(uchar *p, u64 v, int n)
{
	for(int i = 0; i < n; i++)
		p[i] = v >> (8*i);
	return p + n;
}

static uchar*
ps(uchar *p, char *s)
{
	usize n;

	n = s != nil ? strlen(s) : 0;
	p = pv(p, n, 2);
	memmove(p, s, n);
	return p + n;
}

static uchar*
pq(uchar *p, Qid *q)
{
	p = pv(p, q->type, 1);
	p = pv(p, q->vers, 4);
	return pv(p, q->path, 8);
}

uint
convS2M(Fcall *f, uchar *ap, uint nap)
{
	uchar *p;
	uint n;

	n = sizeS2M(f);
	if(n == 0 || n > nap)
		return 0;
	for(int i = 0; f->type == Twalk && i < f->nwname; i++)
		if(f->wname[i] == nil || strlen(f->wname[i]) > 0xFFFF)
			return 0;
	p = pv(ap, n, 4);
	p = pv(p, f->type, 1);
	p = pv(p, f->tag, 2);
	switch(f->type){
	case Tversion:
	case Rversion:
		p = pv(p, f->msize, 4);
		p = ps(p, f->version);
		break;
	case Tflush:
		p = pv(p, f->oldtag, 2);
		break;
	case Tauth:
		p = pv(p, f->afid, 4);
		p = ps(p, f->uname);
		p = ps(p, f->aname);
		break;
	case Tattach:
		p = pv(p, f->fid, 4);
		p = pv(p, f->afid, 4);
		p = ps(p, f->uname);
		p = ps(p, f->aname);
		break;
	case Twalk:
		p = pv(p, f->fid, 4);
		p = pv(p, f->newfid, 4);
		p = pv(p, f->nwname, 2);
		for(int i = 0; i < f->nwname; i++)
			p = ps(p, f->wname[i]);
		break;
	case Topen:
		p = pv(p, f->fid, 4);
		p = pv(p, f->mode, 1);
		break;
	case Tcreate:
		p = pv(p, f->fid, 4);
		p = ps(p, f->name);
		p = pv(p, f->perm, 4);
		p = pv(p, f->mode, 1);
		break;
	case Tread:
		p = pv(p, f->fid, 4);
		p = pv(p, f->offset, 8);
		p = pv(p, f->count, 4);
		break;
	case Twrite:
		p = pv(p, f->fid, 4);
		p = pv(p, f->offset, 8);
		p = pv(p, f->count, 4);
		memmove(p, f->data, f->count);
		p += f->count;
		break;
	case Tclunk:
	case Tremove:
	case Tstat:
		p = pv(p, f->fid, 4);
		break;
	case Twstat:
		p = pv(p, f->fid, 4);
		/* fall through */
	case Rstat:
		p = pv(p, f->nstat, 2);
		memmove(p, f->stat, f->nstat);
		p += f->nstat;
		break;
	case Rerror:
		p = ps(p, f->ename);
		break;
	case Rauth:
		p = pq(p, &f->aqid);
		break;
	case Rattach:
		p = pq(p, &f->qid);
		break;
	case Rwalk:
		p = pv(p, f->nwqid, 2);
		for(int i = 0; i < f->nwqid; i++)
			p = pq(p, &f->wqid[i]);
		break;
	case Ropen:
	case Rcreate:
		p = pq(p, &f->qid);
		p = pv(p, f->iounit, 4);
		break;
	case Rread:
		p = pv(p, f->count, 4);
		memmove(p, f->data, f->count);
		p += f->count;
		break;
	case Rwrite:
		p = pv(p, f->count, 4);
		break;
	}
	if(p != ap + n)
		return 0;
	return n;
}

/* read all of n bytes, or fewer at end of file */
static long
readn(int fd, uchar *p, long n)
{
	long got, k;

	for(got = 0; got < n; got += k)
		if((k = read(fd, p + got, n - got)) <= 0)
			return k < 0 ? -1 : got;
	return got;
}

int
read9pmsg(int fd, void *abuf, uint n)
{
	uchar *buf;
	long k;
	u32 m;

	buf = abuf;
	k = readn(fd, buf, 4);
	if(k <= 0)
		return k;
	if(k < 4){
		werrstr("short 9P message");
		return -1;
	}
	m = buf[0] | buf[1] << 8 | buf[2] << 16 | (u32)buf[3] << 24;
	if(m < 7 || m > n){
		werrstr("bad 9P message size %u", m);
		return -1;
	}
	k = readn(fd, buf + 4, m - 4);
	if(k < 0)
		return -1;
	if(k < m - 4){
		werrstr("short 9P message");
		return -1;
	}
	return m;
}
