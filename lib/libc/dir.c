#include <u.h>
#include <libc.h>

/*
 * dir.c: unpacking and reading directories (docs/abi.md, "Making a
 * call"). convM2D turns a 9P2000 stat record into a Dir, its strings
 * copied into the buffer given; dirread reads a whole directory into a
 * Dir array whose strings follow it in one allocation, so one free()
 * releases it.
 */

enum {
	STATMAX = 4096,	/* a stat record, with the longest name it can carry */
};

static uchar*
getv(uchar *p, int n, u64 *v)
{
	*v = 0;
	for(int i = 0; i < n; i++)
		*v |= (u64)p[i] << (8*i);
	return p + n;
}

int
convM2D(uchar *buf, int nbuf, Dir *d, char *strs)
{
	uchar *p, *ebuf;
	u64 v;
	char *sv[4];
	int ns, i;

	if(nbuf < 2)
		return 0;
	p = buf;
	ebuf = buf + nbuf;

	p += 2;				/* the size field, used by the caller */
	p = getv(p, 2, &v); d->type = v;
	p = getv(p, 4, &v); d->dev = v;
	p = getv(p, 1, &v); d->qid.type = v;
	p = getv(p, 4, &v); d->qid.vers = v;
	p = getv(p, 8, &v); d->qid.path = v;
	p = getv(p, 4, &v); d->mode = v;
	p = getv(p, 4, &v); d->atime = v;
	p = getv(p, 4, &v); d->mtime = v;
	p = getv(p, 8, &v); d->length = v;

	sv[0] = d->name;
	sv[1] = d->uid;
	sv[2] = d->gid;
	sv[3] = d->muid;
	for(i = 0; i < 4; i++){
		if(p + 2 > ebuf)
			return 0;
		ns = p[0] | p[1] << 8;
		p += 2;
		if(p + ns > ebuf)
			return 0;
		memmove(strs, p, ns);
		strs[ns] = 0;
		sv[i] = strs;
		strs += ns + 1;
		p += ns;
	}
	d->name = sv[0];
	d->uid = sv[1];
	d->gid = sv[2];
	d->muid = sv[3];
	return p - buf;
}

long
dirread(int fd, Dir **dp)
{
	uchar *buf, *p, *e;
	char *strs;
	Dir *dirs;
	long cap, n, ts;
	int nd, i, k;

	*dp = nil;
	cap = STATMAX;
	buf = malloc(cap);
	if(buf == nil)
		return -1;
	ts = 0;
	for(;;){
		/* room for a whole record each time: a read too small for the next one fails */
		if(cap - ts < STATMAX){
			uchar *nb;
			nb = malloc(cap * 2);
			if(nb == nil){
				free(buf);
				return -1;
			}
			memmove(nb, buf, ts);
			free(buf);
			buf = nb;
			cap *= 2;
		}
		n = read(fd, buf + ts, cap - ts);
		if(n < 0){
			free(buf);
			return -1;
		}
		if(n == 0)
			break;
		ts += n;
	}

	/* count the whole records, and leave broken trailing bytes alone */
	nd = 0;
	for(p = buf; p + 2 <= buf + ts; ){
		n = (p[0] | p[1] << 8) + 2;
		if(n < 2 || p + n > buf + ts)
			break;
		nd++;
		p += n;
	}
	if(nd == 0){
		free(buf);
		return 0;
	}

	/* the Dir array, then the strings, in one allocation, so free(dp) is all of it */
	dirs = malloc(nd * sizeof(Dir) + ts + 4*nd + 1);
	if(dirs == nil){
		free(buf);
		return -1;
	}
	memset(dirs, 0, nd * sizeof(Dir));
	strs = (char*)dirs + nd * sizeof(Dir);
	e = buf + ts;
	p = buf;
	for(i = 0; i < nd && p < e; i++){
		k = convM2D(p, e - p, &dirs[i], strs);
		if(k <= 0)
			break;
		strs += strlen(dirs[i].name) + 1;
		strs += strlen(dirs[i].uid) + 1;
		strs += strlen(dirs[i].gid) + 1;
		strs += strlen(dirs[i].muid) + 1;
		p += k;
	}
	free(buf);
	*dp = dirs;
	return i;
}

/* one directory's names lie in this shared buffer; the next call writes over them */
static char strs[STATMAX];

int
dirstat(char *name, Dir *d)
{
	uchar *buf;
	int n;

	buf = malloc(STATMAX);
	if(buf == nil)
		return -1;
	n = stat(name, buf, STATMAX);
	if(n < 0){
		free(buf);
		return -1;
	}
	n = convM2D(buf, n, d, strs);
	free(buf);
	if(n <= 0)
		return -1;
	return 0;
}

int
dirfstat(int fd, Dir *d)
{
	uchar buf[STATMAX];
	int n;

	n = fstat(fd, buf, STATMAX);
	if(n < 0)
		return -1;
	n = convM2D(buf, n, d, strs);
	if(n <= 0)
		return -1;
	return 0;
}

void
nulldir(Dir *d)
{
	memset(d, 0, sizeof *d);
	d->name = d->uid = d->gid = d->muid = "";
}