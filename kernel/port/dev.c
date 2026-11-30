#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * What most devices do the same way (Plan 9's dev.c). A device with a
 * fixed set of files describes them in a Dirtab, whose first entry is the
 * directory itself; a device whose files come and go supplies a Devgen
 * that describes its i'th file, and its parent for DEVDOTDOT.
 *
 * Stat records are 9P2000's, the same bytes 9P carries (docs/abi.md).
 */

char eve[] = "torch";

enum {
	BIT16SZ	= 2,
};

int
devno(Rune dc)
{
	for(int i = 0; devtab[i] != nil; i++)
		if(devtab[i]->dc == dc)
			return i;
	return -1;
}

void
devreset(void)
{
	for(int i = 0; devtab[i] != nil; i++)
		if(devtab[i]->reset != nil)
			devtab[i]->reset();
}

void
devinit(void)
{
	for(int i = 0; devtab[i] != nil; i++)
		if(devtab[i]->init != nil)
			devtab[i]->init();
}

/* the last in the table first: #H writes to #S's disks */
void
devshutdown(void)
{
	int i;

	for(i = 0; devtab[i] != nil; i++)
		;
	while(--i >= 0)
		if(devtab[i]->shutdown != nil)
			devtab[i]->shutdown();
}

void
nullstat(uchar *p)
{
	memset(p, 0xFF, STATFIXLEN);
	p[0] = STATFIXLEN - BIT16SZ;
	p[1] = 0;
	memset(p + STATFIXLEN - 4*BIT16SZ, 0, 4*BIT16SZ);	/* the strings, empty */
}

/* p, n bytes of the kernel's memory: what a record says of type, dev and qid wstat never looks at */
int
isnullstat(uchar *p, uint n)
{
	if(n != STATFIXLEN || statcheck(p, n) < 0)
		return 0;
	for(n = 21; n < STATFIXLEN - 4*BIT16SZ; n++)	/* mode, atime, mtime, length */
		if(p[n] != 0xFF)
			return 0;
	return 1;
}

int
openmode(int omode)
{
	if(omode & ~(3|OTRUNC|OCEXEC|ORCLOSE|OEXCL))
		error(Ebadarg);
	omode &= 3;
	return omode == OEXEC ? OREAD : omode;
}

Chan*
devattach(Rune dc, char *spec)
{
	Chan *c;

	USED(spec);
	c = newchan();
	c->type = devno(dc);
	c->qid.type = QTDIR;
	return c;
}

/* a copy of c to walk or open; the caller sets name and mtpt */
Chan*
devclone(Chan *c)
{
	Chan *nc;

	if(c->flag & COPEN)
		panic("devclone: %s is open", c->name);
	nc = newchan();
	nc->type = c->type;
	nc->dev = c->dev;
	nc->qid = c->qid;
	nc->mode = c->mode;
	nc->aux = c->aux;
	return nc;
}

void
devdir(Chan *c, Qid qid, char *name, vlong length, char *user, u32 perm, Dir *db)
{
	db->type = devtab[c->type]->dc;
	db->dev = c->dev;
	db->qid = qid;
	db->mode = perm;
	if(qid.type & QTDIR)
		db->mode |= DMDIR;
	db->atime = db->mtime = nsec() / 1000000000;
	db->length = length;
	db->name = name;
	db->uid = db->gid = db->muid = user;
}

int
devgen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	if(tab == nil)
		return -1;
	if(i == DEVDOTDOT){
		/* one level: the parent of anything is the directory itself, tab[0] */
	}else if(name != nil){
		for(i = 1; i < ntab; i++)
			if(strcmp(tab[i].name, name) == 0)
				break;
		if(i >= ntab)
			return -1;
		tab += i;
	}else{
		i++;		/* tab[0] is the directory, not one of its entries */
		if(i >= ntab)
			return -1;
		tab += i;
	}
	devdir(c, tab->qid, tab->name, tab->length, eve, tab->perm, dp);
	return 1;
}

Chan*
devwalk(Chan *c, char *name, Dirtab *tab, int ntab, Devgen *gen)
{
	Chan *nc;
	Dir dir;

	if(name == nil)
		return devclone(c);
	if(strcmp(name, "..") == 0){
		if(gen(c, nil, tab, ntab, DEVDOTDOT, &dir) != 1)
			return nil;
		nc = devclone(c);
		nc->qid = dir.qid;
		return nc;
	}
	for(int i = 0;; i++){
		switch(gen(c, name, tab, ntab, i, &dir)){
		case -1:
			return nil;
		case 0:
			continue;
		}
		if(strcmp(name, dir.name) == 0){
			nc = devclone(c);
			nc->qid = dir.qid;
			return nc;
		}
	}
}

/* the last element of c's name: what a directory with no entry of its own is called */
static char*
lastname(Chan *c)
{
	char *p, *s;

	if(c->name == nil)
		return "/";
	s = c->name;
	for(p = s; *p != 0; p++)
		if(*p == '/' && p[1] != 0)
			s = p+1;
	return s;
}

int
devstat(Chan *c, uchar *db, int n, Dirtab *tab, int ntab, Devgen *gen)
{
	Dir dir;
	uint k;

	for(int i = 0;; i++){
		switch(gen(c, nil, tab, ntab, i, &dir)){
		case -1:
			if(!(c->qid.type & QTDIR))
				error(Enonexist);
			devdir(c, c->qid, lastname(c), 0, eve, DMDIR|0555, &dir);
			goto Found;
		case 0:
			continue;
		}
		if(dir.qid.path == c->qid.path)
			goto Found;
	}
Found:
	/* too small for it: the size alone, and 2 returned, so the caller can ask again with room (Plan 9's) */
	k = dirout(&dir, db, n);
	if(k == 0)
		error(Eshortstat);
	return k;
}

/* the directory's entries from the next one on, as stat records, as many whole ones as fit */
long
devdirread(Chan *c, char *d, long n, Dirtab *tab, int ntab, Devgen *gen)
{
	Dir dir;
	long k;
	uint dsz;

	k = 0;
	for(;;){
		switch(gen(c, nil, tab, ntab, c->dri, &dir)){
		case -1:
			return k;
		case 0:
			c->dri++;
			continue;
		}
		dsz = dirout(&dir, (uchar*)d + k, n - k);
		if(dsz <= BIT16SZ){
			if(k == 0)
				error(Eshortstat);
			return k;
		}
		k += dsz;
		c->dri++;
	}
}

/* may a file with these permissions be opened so? Only the owner's bits mean anything (D7) */
static int
permits(u32 perm, int omode)
{
	static int need[] = {[OREAD] = 0400, [OWRITE] = 0200, [ORDWR] = 0600, [OEXEC] = 0100};
	int want;

	want = need[omode & 3];
	if(omode & OTRUNC)
		want |= 0200;
	return (perm & want) == (u32)want;
}

Chan*
devopen(Chan *c, int omode, Dirtab *tab, int ntab, Devgen *gen)
{
	Dir dir;

	for(int i = 0;; i++){
		switch(gen(c, nil, tab, ntab, i, &dir)){
		case -1:
			goto Done;
		case 0:
			continue;
		}
		if(dir.qid.path == c->qid.path){
			if(!permits(dir.mode, omode))
				error(Eperm);
			goto Done;
		}
	}
Done:
	if((c->qid.type & QTDIR) && (omode & 3) != OREAD)
		error(Eisdir);
	c->mode = openmode(omode);
	c->flag |= COPEN;
	c->offset = 0;
	c->dri = 0;
	return c;
}

void
devcreate(Chan *c, char *name, int mode, u32 perm)
{
	USED(c);
	USED(name);
	USED(mode);
	USED(perm);
	error(Eperm);
}

void
devremove(Chan *c)
{
	USED(c);
	error(Eperm);
}

/* is p a well-made stat record of n bytes: its size field, and four strings ending at its end? */
int
statcheck(uchar *p, uint n)
{
	enum { Strings = 41 };	/* where the strings start */
	uint o;

	if(n < STATFIXLEN || (uint)(p[0] | p[1] << 8) + BIT16SZ != n)
		return -1;
	o = Strings;
	for(int i = 0; i < 4; i++){
		if(o + BIT16SZ > n)
			return -1;
		o += BIT16SZ + (p[o] | p[o+1] << 8);
	}
	return o == n ? 0 : -1;
}

int
devwstat(Chan *c, uchar *db, int n)
{
	USED(c);
	USED(db);
	USED(n);
	error(Eperm);
}

long
readstr(vlong off, char *buf, long n, char *str)
{
	long size;

	size = strlen(str);
	if(off < 0 || off >= size)
		return 0;
	if(off + n > size)
		n = size - off;
	memmove(buf, str + off, n);
	return n;
}

/* a number as Plan 9's devices give one: width-1 characters wide, then a blank */
long
readnum(vlong off, char *buf, long n, vlong val, int width)
{
	char tmp[64];

	if(width > (int)sizeof tmp - 1)
		width = sizeof tmp - 1;
	snprint(tmp, sizeof tmp, "%*lld ", width-1, val);
	return readstr(off, buf, n, tmp);
}

/*
 * 9P2000 stat records: size[2] type[2] dev[4] qid[13] mode[4] atime[4]
 * mtime[4] length[8] name[s] uid[s] gid[s] muid[s], little-endian, each
 * string a 2-byte length and its bytes; size counts what follows it.
 */
static uchar*
put(uchar *p, u64 v, int n)
{
	for(int i = 0; i < n; i++)
		*p++ = v >> (8*i);
	return p;
}

static uchar*
putstr(uchar *p, char *s)
{
	usize n;

	n = s != nil ? strlen(s) : 0;
	p = put(p, n, 2);
	memmove(p, s, n);
	return p + n;
}

uint
sizeD2M(Dir *d)
{
	char *sv[4] = {d->name, d->uid, d->gid, d->muid};
	uint n;

	n = STATFIXLEN;
	for(int i = 0; i < 4; i++)
		if(sv[i] != nil)
			n += strlen(sv[i]);
	return n;
}

uint
convD2M(Dir *d, uchar *buf, uint nbuf)
{
	uint n;
	uchar *p;

	n = sizeD2M(d);
	if(nbuf < BIT16SZ)
		return 0;
	if(nbuf < n){
		put(buf, n - BIT16SZ, 2);	/* as Plan 9: the size alone, so the caller knows what's needed */
		return BIT16SZ;
	}
	p = put(buf, n - BIT16SZ, 2);
	p = put(p, d->type, 2);
	p = put(p, d->dev, 4);
	p = put(p, d->qid.type, 1);
	p = put(p, d->qid.vers, 4);
	p = put(p, d->qid.path, 8);
	p = put(p, d->mode, 4);
	p = put(p, d->atime, 4);
	p = put(p, d->mtime, 4);
	p = put(p, d->length, 8);
	p = putstr(p, d->name);
	p = putstr(p, d->uid);
	p = putstr(p, d->gid);
	putstr(p, d->muid);
	return n;
}

/*
 * The record goes into memory of the kernel's and then out whole: the user's may
 * fault, and the fault wait, and a name that's in a device's buffer
 * (procgen's) be another's by the time it was copied.
 */
uint
dirout(Dir *d, uchar *buf, uint nbuf)
{
	uchar k[Maxdirrec];
	uint n;

	if(sizeD2M(d) > sizeof k)
		error(Egreg);
	n = convD2M(d, k, nbuf < sizeof k ? nbuf : sizeof k);
	memmove(buf, k, n);
	return n;
}
