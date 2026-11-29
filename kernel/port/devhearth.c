#include "hearthsys.h"
#include "hearth/hearth.h"

/*
 * #H, Hearth in the kernel (docs/storage.md, "In the kernel: #H"). ctl
 * attaches a file system on a file used as a disk (a partition of #S)
 * under a name, and detaches it; each attached file system is a
 * directory, its tree, and name.ctl beside it.
 *
 * A file in a tree is known by its inode: a qid's path is the inode's
 * number with its generation above, so a Chan to a file removed since
 * (its slot taken by another file) finds nothing rather than the other
 * file. A Chan holds the inode only while it's open (Hopen, its aux).
 * Chan.dev says which file system: the slot's index, and above it a
 * serial number given at attach, so a Chan into a file system detached
 * since finds nothing either, even once another is attached there.
 *
 * Locks. The shared code takes none: a slot's lk is held across each
 * call into it, and its fs and id change only with lk held, so an
 * operation takes lk and then looks (slotof). hlk guards the table (each
 * slot's busy, name, path, id as the top directory shows them) and is
 * only ever held for a moment: never across I/O, nor while waiting for a
 * slot's lk, so one slow disk holds up only its own file system. An
 * attach or detach under way marks its slot busy: not to be had, not
 * shown, its name taken. User memory is only touched through a buffer of
 * the kernel's with no lock held, so a fault that fails can't leave a
 * block or a file system held.
 *
 * The kernel process hsync commits each file system's running
 * transaction every 5 seconds.
 */

enum {
	/* the top directory's files; a tree's qid paths are inodes' */
	Qtop,
	Qctl,
	Qfsctl	= 3,		/* path: the slot's id above 8 bits */

	Nfs	= 16,
	Syncms	= 5000,
	Maxname	= KNAMELEN - 5,	/* room for ".ctl" */
	Statelen = 2048,	/* ctl's text: a line a file system */
	Iochunk	= 128*1024,	/* a read or write goes through the kernel this much at a time */
	Maxstat	= 64*1024,	/* the largest stat record wstat takes */
};

#define QPATH(ip)	((u64)(ip)->d.gen << 32 | (ip)->d.ino)
#define QINO(path)	((path) & 0xFFFFFFFF)
#define QGEN(path)	((u32)((path) >> 32))

#define Edetached	"hearth: file system not attached"
#define Eexcl		"exclusive use file already open"
#define Ebadoff		"bad offset in directory read"

typedef struct Hslot Hslot;
typedef struct Hopen Hopen;

struct Hslot {
	QLock	lk;		/* across each call into fs */
	Hfs	*fs;		/* nil: free */
	int	busy;		/* an attach or a detach under way */
	Bdev	*dev;
	Chan	*dc;		/* the file attached, a reference held */
	u32	id;		/* its Chans' dev: serial << 8 | index */
	char	name[KNAMELEN];
	char	ctlname[KNAMELEN];	/* name.ctl, which topgen gives devdir to keep */
	char	*path;		/* what it was attached from */
	int	rdonly;
	u32	rootgen;
};

/* an open file's */
struct Hopen {
	Hinode	*ip;		/* held while it's open */
	/* a directory being read */
	u64	diroff;		/* where the next entry is */
	vlong	dirpos;		/* the offset a read going on with the listing comes at */
	u32	dirvers;	/* the directory's version when diroff was found */
	char	last[Hmaxname+1];	/* the last name given, to find the place again after a change */
};

static QLock hlk;
static Hslot slots[Nfs];
static u32 serial;
static int syncing;		/* hsync has been started */
static Rendez syncr;

static u32
g32(uchar *p)
{
	return p[0] | p[1]<<8 | p[2]<<16 | (u32)p[3]<<24;
}

static u64
g64(uchar *p)
{
	return g32(p) | (u64)g32(p+4) << 32;
}

static Qid
iqid(Hinode *ip)
{
	Qid q;

	q.path = QPATH(ip);
	q.vers = ip->d.vers;
	q.type = QTFILE;
	if(ip->d.mode & DMDIR)
		q.type |= QTDIR;
	if(ip->d.mode & DMAPPEND)
		q.type |= QTAPPEND;
	if(ip->d.mode & DMEXCL)
		q.type |= QTEXCL;
	return q;
}

/* the slot of the tree id names, its lk held; error if it was detached */
static Hslot*
slotof(u32 id)
{
	Hslot *s;
	u32 i;

	i = id & 0xFF;
	if(i >= Nfs)
		error(Edetached);
	s = &slots[i];
	qlock(&s->lk);
	if(s->fs == nil || s->id != id){
		qunlock(&s->lk);
		error(Edetached);
	}
	return s;
}

/* shown in the top directory: with hlk held */
static int
shown(Hslot *s)
{
	return s->fs != nil && !s->busy;
}

/* the Chan's inode, a reference held: error if the file is gone */
static Hinode*
inodeof(Hfs *fs, Chan *c)
{
	Hopen *o;
	Hinode *ip;

	o = c->aux;
	if(o != nil){
		o->ip->ref++;
		return o->ip;
	}
	ip = hiopen(fs, QINO(c->qid.path), QGEN(c->qid.path));
	if(ip == nil)
		error(Enonexist);
	return ip;
}

/* may a file with these permissions be opened so? Only the owner's bits mean anything (D7) */
static void
permit(u32 perm, int omode)
{
	static int need[] = {[OREAD] = 0400, [OWRITE] = 0200, [ORDWR] = 0600, [OEXEC] = 0100};
	int want;

	want = need[omode & 3];
	if(omode & OTRUNC)
		want |= 0200;
	if((perm & want) != (u32)want)
		error(Eperm);
}

/* the last part of the name a Chan was reached by: its file's, unless that's been changed */
static char*
lastname(Chan *c)
{
	char *p, *n;

	n = c->name != nil ? c->name : "";
	for(p = n; *p != 0; p++)
		if(*p == '/' && p[1] != 0)
			n = p+1;
	return n;
}

/* the name of ino in directory dp, in e, perhaps hint: 0 if it has none (removed, but open) */
static int
entname(Hfs *fs, Hinode *dp, u64 ino, char *hint, Hdirent *e)
{
	u64 off;
	int n;

	n = strlen(hint);
	if(n > 0 && n <= Hmaxname && hlookup(fs, dp, hint, n) == ino){
		kstrcpy(e->name, hint, sizeof e->name);
		return 1;
	}
	off = 0;
	while(hdirnext(fs, dp, &off, e))
		if(e->ino == ino)
			return 1;
	return 0;
}

/*
 * ip's name, for a stat: the root's is the slot's. One removed while
 * open (its directory perhaps gone too) is the name it was reached by.
 */
static void
nameof(Hslot *s, Chan *c, Hinode *ip, Hdirent *e)
{
	Hinode *volatile dp;
	volatile int ok;

	if(ip->d.ino == Iroot){
		kstrcpy(e->name, s->name, sizeof e->name);
		return;
	}
	ok = 0;
	dp = nil;
	if(!waserror()){
		if(!ip->removed){
			dp = higet(s->fs, ip->d.parent);
			ok = entname(s->fs, dp, ip->d.ino, lastname(c), e);
		}
		poperror();
	}else if(!c->aux)
		nexterror();	/* not open, so not removed: a real error */
	hiput(s->fs, dp);
	if(!ok)
		kstrcpy(e->name, lastname(c), sizeof e->name);
}

static void
dirof(Hslot *s, Hinode *ip, char *name, char *uid, Dir *d)
{
	hnameof(s->fs, ip->d.uid, uid);
	d->type = 'H';
	d->dev = s->id;
	d->qid = iqid(ip);
	d->mode = ip->d.mode & (DMDIR|DMAPPEND|DMEXCL|0777);
	d->atime = ip->d.atime / 1000000000;
	d->mtime = ip->d.mtime / 1000000000;
	d->length = (ip->d.mode & DMDIR) ? 0 : ip->d.length;
	d->name = name;
	d->uid = d->gid = d->muid = uid;
}

/* The top directory: ctl, then each file system's tree and ctl. */
static int
topgen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	Hslot *s;
	Qid q;
	int k;

	USED(name);
	USED(tab);
	USED(ntab);
	q.vers = 0;
	if(i == DEVDOTDOT || i == 0){
		q.path = i == 0 ? Qctl : Qtop;
		q.type = i == 0 ? QTFILE : QTDIR;
		devdir(c, q, i == 0 ? "ctl" : "#H", 0, eve, i == 0 ? 0660 : DMDIR|0555, dp);
		return 1;
	}
	k = (i - 1) / 2;
	if(k >= Nfs)
		return -1;
	s = &slots[k];
	qlock(&hlk);
	if(!shown(s)){
		qunlock(&hlk);
		return 0;
	}
	/* the names are the slot's own, kept until it's attached again */
	if(i % 2 == 1){
		q.path = (u64)s->rootgen << 32 | Iroot;
		q.type = QTDIR;
		devdir(c, q, s->name, 0, eve, DMDIR|0755, dp);
		dp->dev = s->id;
	}else{
		q.path = (u64)s->id << 8 | Qfsctl;
		q.type = QTFILE;
		devdir(c, q, s->ctlname, 0, eve, 0660, dp);
	}
	qunlock(&hlk);
	return 1;
}

static Chan*
hattach(char *spec)
{
	return devattach('H', spec);
}

/* a walk in the top directory */
static Chan*
topwalk(Chan *c, char *name)
{
	Chan *nc;
	Hslot *s;
	int i;

	if(c->qid.path != Qtop)
		return nil;
	if(strcmp(name, "..") == 0)
		return devclone(c);
	nc = nil;
	if(strcmp(name, "ctl") == 0){
		nc = devclone(c);
		nc->qid.path = Qctl;
		nc->qid.type = QTFILE;
		return nc;
	}
	qlock(&hlk);
	for(i = 0; i < Nfs; i++){
		s = &slots[i];
		if(!shown(s))
			continue;
		if(strcmp(s->ctlname, name) == 0){
			nc = devclone(c);
			nc->qid.path = (u64)s->id << 8 | Qfsctl;
			nc->qid.type = QTFILE;
			break;
		}
		if(strcmp(s->name, name) == 0){
			nc = devclone(c);
			nc->dev = s->id;
			nc->qid.path = (u64)s->rootgen << 32 | Iroot;
			nc->qid.type = QTDIR;
			break;
		}
	}
	qunlock(&hlk);
	return nc;
}

static Chan*
hwalk(Chan *c, char *name)
{
	Hslot *s;
	Hinode *volatile dp, *volatile ip;
	Chan *nc;
	u64 ino;

	if(name == nil)
		return devclone(c);
	if(c->dev == 0)
		return topwalk(c, name);
	s = slotof(c->dev);
	dp = ip = nil;
	if(waserror()){
		hiput(s->fs, ip);
		hiput(s->fs, dp);
		qunlock(&s->lk);
		nexterror();
	}
	nc = nil;
	dp = inodeof(s->fs, c);
	if(strcmp(name, "..") == 0){
		if(dp->d.ino == Iroot){
			/* out of the tree, into #H */
			nc = devclone(c);
			nc->dev = 0;
			nc->qid.path = Qtop;
			nc->qid.vers = 0;
			nc->qid.type = QTDIR;
			goto Out;
		}
		ip = higet(s->fs, dp->d.parent);
	}else if(dp->d.mode & DMDIR){
		ino = hlookup(s->fs, dp, name, strlen(name));
		if(ino == 0)
			goto Out;
		ip = higet(s->fs, ino);
	}else
		goto Out;
	nc = devclone(c);
	nc->qid = iqid(ip);
Out:
	poperror();
	hiput(s->fs, ip);
	hiput(s->fs, dp);
	qunlock(&s->lk);
	return nc;
}

static int
hstat(Chan *c, uchar *db, int n)
{
	Hslot *s;
	Hinode *volatile ip;
	Hdirent e;
	char uid[Hnamesz];
	uchar kb[STATFIXLEN + Hmaxname + 3*Hnamesz];
	Dir d;
	uint k;

	if(c->dev == 0)
		return devstat(c, db, n, nil, 0, topgen);
	s = slotof(c->dev);
	ip = nil;
	if(waserror()){
		hiput(s->fs, ip);
		qunlock(&s->lk);
		nexterror();
	}
	ip = inodeof(s->fs, c);
	nameof(s, c, ip, &e);
	dirof(s, ip, e.name, uid, &d);
	k = convD2M(&d, kb, n < (int)sizeof kb ? n : (int)sizeof kb);
	if(k == 0)
		error(Eshortstat);
	poperror();
	hiput(s->fs, ip);
	qunlock(&s->lk);
	memmove(db, kb, k);	/* the caller's memory, touched with no lock held */
	return k;
}

static Chan*
hopen(Chan *c, int omode)
{
	Hslot *s;
	Hinode *volatile ip;
	Hopen *volatile o;

	if(c->dev == 0)
		return devopen(c, omode, nil, 0, topgen);
	s = slotof(c->dev);
	ip = nil;
	o = nil;
	if(waserror()){
		hiput(s->fs, ip);
		qunlock(&s->lk);
		free(o);
		nexterror();
	}
	o = malloc(sizeof *o);
	if(o == nil)
		error(Enomem);
	ip = inodeof(s->fs, c);
	permit(ip->d.mode, omode);
	if((ip->d.mode & DMDIR) && ((omode & 3) != OREAD || (omode & OTRUNC)))
		error(Eisdir);
	if((ip->d.mode & DMEXCL) && ip->nopen > 0)
		error(Eexcl);
	if((omode & 3) != OREAD || (omode & OTRUNC))
		hwritable(s->fs);
	/* an append-only file only grows (Plan 9's file servers) */
	if((omode & OTRUNC) && !(ip->d.mode & (DMDIR|DMAPPEND)) && ip->d.length > 0)
		htrunc(s->fs, ip, 0);
	ip->nopen++;
	poperror();
	qunlock(&s->lk);
	memset(o, 0, sizeof *o);
	o->ip = ip;
	c->aux = o;
	c->qid = iqid(ip);
	c->mode = openmode(omode);
	c->flag |= COPEN;
	c->offset = 0;
	return c;
}

static void
hcreate1(Chan *c, char *name, int omode, u32 perm)
{
	Hslot *s;
	Hinode *volatile dp;
	Hinode *ip;
	Hopen *volatile o;
	u32 mode;

	if(c->dev == 0)
		error(Eperm);
	if((perm & DMDIR) && ((omode & 3) != OREAD || (omode & OTRUNC)))
		error(Eisdir);
	s = slotof(c->dev);
	dp = nil;
	o = nil;
	if(waserror()){
		hiput(s->fs, dp);
		qunlock(&s->lk);
		free(o);
		nexterror();
	}
	o = malloc(sizeof *o);
	if(o == nil)
		error(Enomem);
	dp = inodeof(s->fs, c);
	if(!(dp->d.mode & DMDIR))
		error(Enotdir);
	permit(dp->d.mode, OWRITE);
	/* the directory's permissions limit the new file's, as Plan 9's */
	if(perm & DMDIR)
		mode = (perm & ~0777) | (perm & dp->d.mode & 0777);
	else
		mode = (perm & ~0666) | (perm & dp->d.mode & 0666);
	ip = hcreate(s->fs, dp, name, mode, 0);
	ip->nopen++;
	poperror();
	hiput(s->fs, dp);
	qunlock(&s->lk);
	memset(o, 0, sizeof *o);
	o->ip = ip;
	c->aux = o;
	c->qid = iqid(ip);
	c->mode = openmode(omode);
	c->flag |= COPEN;
	c->offset = 0;
}

/* an open file's inode let go */
static void
hclose(Chan *c)
{
	Hslot *s;
	Hopen *o;

	o = c->aux;
	if(o == nil)
		return;
	c->aux = nil;
	/* a file system with an open file can't be detached, so the slot is there */
	s = slotof(c->dev);
	o->ip->nopen--;
	hiput(s->fs, o->ip);
	qunlock(&s->lk);
	free(o);
}

/*
 * The directory changed since the last read: find the place again,
 * after the last name given if it's still there (an inline directory's
 * records move up when one is removed), or else at the first record at
 * or past where it was (a block's removed record is joined to the one
 * before).
 */
static void
resync(Hfs *fs, Hopen *o)
{
	Hdirent e;
	u64 pos, at, place;

	place = ~0ULL;
	pos = 0;
	for(;;){
		at = pos;
		if(!hdirnext(fs, o->ip, &at, &e))
			break;
		if(o->last[0] != 0 && strcmp(e.name, o->last) == 0){
			o->diroff = at;
			return;
		}
		if(place == ~0ULL && pos >= o->diroff)
			place = pos;
		pos = at;
	}
	o->diroff = place != ~0ULL ? place : pos;
}

/* the directory's entries from where the last read left off, as stat records, as many whole ones as fit */
static long
dirread(Hslot *s, Hopen *o, uchar *buf, long n, vlong off)
{
	Hinode *volatile ip;
	Hdirent e;
	char uid[Hnamesz];
	Dir d;
	u64 at;
	long k;
	uint sz;

	if(off == 0){
		o->diroff = 0;
		o->dirpos = 0;
		o->last[0] = 0;
	}else if(off != o->dirpos)
		error(Ebadoff);
	else if(o->dirvers != o->ip->d.vers)
		resync(s->fs, o);
	o->dirvers = o->ip->d.vers;
	k = 0;
	for(;;){
		at = o->diroff;
		if(!hdirnext(s->fs, o->ip, &at, &e))
			break;
		ip = higet(s->fs, e.ino);
		if(waserror()){
			hiput(s->fs, ip);
			nexterror();
		}
		dirof(s, ip, e.name, uid, &d);
		poperror();
		hiput(s->fs, ip);
		sz = convD2M(&d, buf + k, n - k);
		if(sz <= 2){
			if(k == 0)
				error(Eshortstat);
			break;
		}
		k += sz;
		o->diroff = at;
		kstrcpy(o->last, e.name, sizeof o->last);
	}
	o->dirpos += k;
	return k;
}

static long
topread(Chan *c, void *buf, long n, vlong off)
{
	Hslot *s;
	char *t;
	int i, k;
	long r;
	Hfs *fs;

	if(c->qid.path == Qtop)
		return devdirread(c, buf, n, nil, 0, topgen);
	t = malloc(Statelen);
	if(t == nil)
		error(Enomem);
	if(waserror()){
		free(t);
		nexterror();
	}
	if(c->qid.path == Qctl){
		k = 0;
		qlock(&hlk);
		for(i = 0; i < Nfs; i++){
			s = &slots[i];
			if(shown(s))
				k += snprint(t+k, Statelen-k, "attach %s %s%s\n", s->name, s->path,
					s->rdonly ? " readonly" : "");
		}
		qunlock(&hlk);
		t[k] = 0;
		r = ctlread(c, buf, n, off, t, "attach name file [readonly]\ndetach name\nsync name\n");
	}else{
		s = slotof((u32)(c->qid.path >> 8));
		fs = s->fs;
		snprint(t, Statelen, "# blocks %llu free %llu\n# inodes %llu\n# journal %llu\n"
			"# commits %llu checkpoints %llu replayed %llu\n%s",
			fs->sb.nblock, fs->sb.nfree, fs->sb.ninode, fs->sb.jlen,
			fs->ncommit, fs->ncheckpoint, fs->nreplayed,
			fs->broken ? "# damaged\n" : fs->rdonly ? "# read-only\n" : "");
		qunlock(&s->lk);
		r = ctlread(c, buf, n, off, t, "sync\n");
	}
	poperror();
	free(t);
	return r;
}

/*
 * A read or write of an open file or directory, through a buffer of the
 * kernel's: user memory is touched only with no lock held.
 */
static long
fileio(Chan *c, uchar *ubuf, long n, vlong off, int write)
{
	Hslot *s;
	Hopen *o;
	uchar *volatile kb;
	volatile long done;
	long k, r;

	if(off < 0 || n < 0)
		error(Ebadarg);
	o = c->aux;
	kb = malloc(n < Iochunk ? (n > 0 ? n : 1) : Iochunk);
	if(kb == nil)
		error(Enomem);
	done = 0;
	if(waserror()){
		free(kb);
		if(done > 0)
			return done;	/* what was done stands */
		nexterror();
	}
	do{
		k = n - done;
		if(k > Iochunk)
			k = Iochunk;
		if(write)
			memmove(kb, ubuf + done, k);
		s = slotof(c->dev);
		if(waserror()){
			qunlock(&s->lk);
			nexterror();
		}
		if(o->ip->d.mode & DMDIR)
			r = dirread(s, o, kb, k, off);
		else if(write)
			r = hwrite(s->fs, o->ip, kb, k, off + done);
		else
			r = hread(s->fs, o->ip, kb, k, off + done);
		poperror();
		qunlock(&s->lk);
		if(!write)
			memmove(ubuf + done, kb, r);
		done += r;
	}while(done < n && r == k && !(o->ip->d.mode & DMDIR));
	poperror();
	free(kb);
	return done;
}

static long
hread1(Chan *c, void *buf, long n, vlong off)
{
	if(c->dev == 0)
		return topread(c, buf, n, off);
	return fileio(c, buf, n, off, 0);
}

static void
syncproc(void *arg)
{
	Hslot *s;
	Hfs *fs;
	u32 id;
	int i;

	USED(arg);
	for(;;){
		tsleepkeep(&syncr, return0, nil, Syncms);
		for(i = 0; i < Nfs; i++){
			s = &slots[i];
			qlock(&hlk);
			id = shown(s) ? s->id : 0;
			qunlock(&hlk);
			if(id == 0)
				continue;
			qlock(&s->lk);
			fs = s->fs;
			if(fs != nil && s->id == id && !fs->rdonly && !fs->broken && (fs->tx.n > 0 || fs->sbdirty)){
				if(waserror())
					print("hearth: %s: commit: %s\n", s->name, up->errstr);
				else{
					hcommit(fs);
					poperror();
				}
			}
			qunlock(&s->lk);
		}
	}
}

static int
samefile(Chan *a, Chan *b)
{
	return a->type == b->type && a->dev == b->dev && a->qid.path == b->qid.path;
}

static void
checkname(char *name)
{
	int n;

	n = strlen(name);
	if(n > Maxname)
		error(Etoolong);
	if(n == 0 || strchr(name, '/') != nil || strcmp(name, "ctl") == 0 || strcmp(name, ".") == 0 ||
	   strcmp(name, "..") == 0 || (n >= 4 && strcmp(name + n - 4, ".ctl") == 0))
		errorf("bad file system name: %s", name);
}

/* the slot attached under name, busy: error if there's none. hlk held */
static Hslot*
take(char *name)
{
	int i;

	for(i = 0; i < Nfs; i++)
		if(shown(&slots[i]) && strcmp(slots[i].name, name) == 0){
			slots[i].busy = 1;
			return &slots[i];
		}
	qunlock(&hlk);
	errorf("%s isn't attached", name);
}

/*
 * The slot is had and its name taken under hlk, which is then let go:
 * opening the file may walk through a tree of #H's (one bound at /).
 */
static void
attach(char *name, char *path, int rdonly)
{
	Hslot *s;
	Chan *volatile dc;
	Bdev *volatile dev;
	Hfs *volatile fs;
	char *volatile p;
	Hinode *ip;
	volatile int start;	/* changed after waserror and read in its handler */
	int i;
	u32 gen;

	checkname(name);
	qlock(&hlk);
	s = nil;
	for(i = 0; i < Nfs; i++){
		if((slots[i].fs != nil || slots[i].busy) && strcmp(slots[i].name, name) == 0){
			qunlock(&hlk);
			errorf("%s is attached already", name);
		}
		if(slots[i].fs == nil && !slots[i].busy && s == nil)
			s = &slots[i];
	}
	if(s == nil){
		qunlock(&hlk);
		error("too many file systems attached");
	}
	s->busy = 1;
	kstrcpy(s->name, name, sizeof s->name);
	start = !syncing;
	syncing = 1;
	qunlock(&hlk);

	dc = nil;
	dev = nil;
	fs = nil;
	p = nil;
	if(waserror()){
		if(fs != nil){
			fs->broken = 1;		/* refused: nothing written, the journal as it was */
			if(!waserror()){
				hunmount(fs);
				poperror();
			}
		}
		if(dev != nil && !waserror()){
			bdevclose(dev);
			poperror();
		}
		qlock(&hlk);
		s->dc = nil;
		s->busy = 0;
		if(start)
			syncing = 0;
		qunlock(&hlk);
		cclose(dc);
		free(p);
		nexterror();
	}
	if(start && kproc("hsync", syncproc, nil) == nil)
		error(Enomem);
	start = 0;
	dc = namec(path, Aopen, rdonly ? OREAD : ORDWR, 0);
	qlock(&hlk);
	for(i = 0; i < Nfs; i++)
		if(&slots[i] != s && slots[i].dc != nil && samefile(slots[i].dc, dc))
			break;
	if(i == Nfs)
		s->dc = dc;
	qunlock(&hlk);
	if(i < Nfs)
		errorf("%s is attached already, as %s", path, slots[i].name);
	p = kstrdup(path);
	dev = bdevopen(dc);
	fs = hmount(dev, rdonly);
	ip = higet(fs, Iroot);
	gen = ip->d.gen;
	i = (ip->d.mode & DMDIR) != 0;
	hiput(fs, ip);
	if(!i)
		hbad(fs, 1);
	poperror();
	qlock(&hlk);
	qlock(&s->lk);
	s->fs = fs;
	s->dev = dev;
	s->path = p;
	s->rdonly = rdonly;
	s->rootgen = gen;
	serial++;
	s->id = (serial & 0xFFFFFF) << 8 | (u32)(s - slots);
	snprint(s->ctlname, sizeof s->ctlname, "%s.ctl", name);
	s->busy = 0;
	qunlock(&s->lk);
	qunlock(&hlk);
	print("torch: hearth: %s: %s, %llu blocks, %llu free%s; replayed %llu\n", name, path,
		fs->sb.nblock, fs->sb.nfree, fs->unclean ? ", not unmounted cleanly" : "", fs->nreplayed);
}

static void
detach(char *name)
{
	Hslot *s;
	Bdev *dev;
	Chan *dc;
	char *p;

	qlock(&hlk);
	s = take(name);
	qunlock(&hlk);
	qlock(&s->lk);
	if(waserror()){
		qunlock(&s->lk);
		qlock(&hlk);
		s->busy = 0;
		qunlock(&hlk);
		nexterror();
	}
	hunmount(s->fs);	/* error if a file's open: still attached */
	poperror();
	dev = s->dev;
	dc = s->dc;
	p = s->path;
	s->fs = nil;
	s->dev = nil;
	qunlock(&s->lk);
	/* busy until the disk is let go, so it can't be attached again before */
	if(waserror()){
		qlock(&hlk);
		s->dc = nil;
		s->path = nil;
		s->busy = 0;
		qunlock(&hlk);
		cclose(dc);
		free(p);
		nexterror();
	}
	bdevclose(dev);
	poperror();
	qlock(&hlk);
	s->dc = nil;
	s->path = nil;
	s->busy = 0;
	qunlock(&hlk);
	cclose(dc);
	free(p);
}

static void
syncfs(u32 id)
{
	Hslot *s;

	s = slotof(id);
	if(waserror()){
		qunlock(&s->lk);
		nexterror();
	}
	hsync(s->fs);
	poperror();
	qunlock(&s->lk);
}

static void
topctl(void *arg, int nf, char **f, char *line)
{
	Hslot *s;
	u32 id;

	USED(arg);
	if(nf == 3 && strcmp(f[0], "attach") == 0)
		attach(f[1], f[2], 0);
	else if(nf == 4 && strcmp(f[0], "attach") == 0 && strcmp(f[3], "readonly") == 0)
		attach(f[1], f[2], 1);
	else if(nf == 2 && strcmp(f[0], "detach") == 0)
		detach(f[1]);
	else if(nf == 2 && strcmp(f[0], "sync") == 0){
		qlock(&hlk);
		s = take(f[1]);
		s->busy = 0;	/* taken only to find it */
		id = s->id;
		qunlock(&hlk);
		syncfs(id);
	}else
		errorf("unknown control message: %s", line);
}

static void
fsctl(void *arg, int nf, char **f, char *line)
{
	Chan *c;

	c = arg;
	if(nf == 1 && strcmp(f[0], "sync") == 0)
		syncfs((u32)(c->qid.path >> 8));
	else
		errorf("unknown control message: %s", line);
}

static long
hwrite1(Chan *c, void *buf, long n, vlong off)
{
	if(c->dev == 0){
		if(c->qid.path == Qtop)
			error(Eisdir);
		if(c->qid.path == Qctl)
			ctlwrite(c, buf, n, topctl, nil);
		else
			ctlwrite(c, buf, n, fsctl, c);
		return n;
	}
	return fileio(c, buf, n, off, 1);
}

/* the file's name taken out of its directory; the Chan is closed whether or not it was */
static void
hremove1(Chan *c)
{
	Hslot *s;
	Hinode *volatile ip, *volatile dp;
	Hdirent e;

	if(waserror()){
		hclose(c);
		nexterror();
	}
	if(c->dev == 0)
		error(Eperm);
	s = slotof(c->dev);
	ip = dp = nil;
	if(waserror()){
		hiput(s->fs, dp);
		hiput(s->fs, ip);
		qunlock(&s->lk);
		nexterror();
	}
	ip = inodeof(s->fs, c);
	if(ip->d.ino == Iroot)
		error(Eperm);
	if(ip->removed)
		error(Enonexist);
	dp = higet(s->fs, ip->d.parent);
	permit(dp->d.mode, OWRITE);
	if(!entname(s->fs, dp, ip->d.ino, lastname(c), &e))
		error(Enonexist);
	hremove(s->fs, dp, e.name);
	poperror();
	hiput(s->fs, dp);
	hiput(s->fs, ip);
	qunlock(&s->lk);
	poperror();
	hclose(c);
}

/*
 * A stat record's changes: the name (in the same directory), the
 * length, the permissions, the time it was changed. Fields "left as
 * they are" are ~0, or empty strings; a record leaving every one asks
 * for the file's changes to be on the disk (Plan 9's, and fsync's).
 * Everything that could refuse is asked first, so a refusal changes
 * nothing; only an error of the disk's, or no room, can come between
 * the changes.
 */
static int
hwstat1(Chan *c, uchar *ub, int n)
{
	Hslot *s;
	Hinode *volatile ip, *volatile dp;
	uchar *volatile db;
	Hdirent e;
	char *str[4], name[Hmaxname+1];
	int len[4], i, o, keep;
	u32 mode, mtime;
	u64 length;

	if(c->dev == 0)
		error(Eperm);
	if(n < STATFIXLEN || n > Maxstat)
		error(Ebadstat);
	/* the record is the caller's: a copy, checked again, can't change under the checks */
	db = malloc(n);
	if(db == nil)
		error(Enomem);
	if(waserror()){
		free(db);
		nexterror();
	}
	memmove(db, ub, n);
	if(statcheck(db, n) < 0)
		error(Ebadstat);
	mode = g32(db + 21);
	mtime = g32(db + 29);
	length = g64(db + 33);
	o = 41;
	keep = mode == ~0U && mtime == ~0U && length == ~0ULL && g32(db + 25) == ~0U;
	for(i = 0; i < 4; i++){
		len[i] = db[o] | db[o+1] << 8;
		str[i] = (char*)db + o + 2;
		o += 2 + len[i];
		keep &= len[i] == 0;
	}
	for(i = 1; i < 3; i++)
		if(len[i] != 0 && (len[i] != (int)strlen(eve) || memcmp(str[i], eve, len[i]) != 0))
			error(Eperm);	/* one owner (D7) */
	if(len[0] > Hmaxname)
		error(Etoolong);
	memmove(name, str[0], len[0]);
	name[len[0]] = 0;
	s = slotof(c->dev);
	ip = dp = nil;
	if(waserror()){
		hiput(s->fs, dp);
		hiput(s->fs, ip);
		qunlock(&s->lk);
		nexterror();
	}
	ip = inodeof(s->fs, c);
	if(keep){
		hsync(s->fs);
		goto Out;
	}
	hwritable(s->fs);
	if(mode != ~0U && (mode & DMDIR) != (ip->d.mode & DMDIR))
		error(Eperm);
	if(length != ~0ULL){
		if(ip->d.mode & DMDIR)
			error(Eisdir);
		permit(ip->d.mode, OWRITE);
	}
	if(len[0] > 0){
		if(ip->d.ino == Iroot || ip->removed)
			error(Eperm);
		hcheckname(name, len[0]);
		dp = higet(s->fs, ip->d.parent);
		permit(dp->d.mode, OWRITE);
		if(!entname(s->fs, dp, ip->d.ino, lastname(c), &e))
			error(Enonexist);
		if(strcmp(e.name, name) != 0 && hlookup(s->fs, dp, name, len[0]) != 0)
			error(Eexist);
	}
	if(length != ~0ULL)
		htrunc(s->fs, ip, length);
	if(len[0] > 0)
		hrename(s->fs, dp, e.name, name);
	if(mode != ~0U || mtime != ~0U){
		htxbegin(s->fs);
		if(waserror()){
			htxerr(s->fs);
			nexterror();
		}
		if(mode != ~0U)
			ip->d.mode = (ip->d.mode & DMDIR) | (mode & (DMAPPEND|DMEXCL|0777));
		if(mtime != ~0U)
			ip->d.mtime = mtime * 1000000000ULL;
		ip->d.ctime = nsec();
		hiupdate(s->fs, ip);
		poperror();
		htxend(s->fs);
	}
Out:
	poperror();
	hiput(s->fs, dp);
	hiput(s->fs, ip);
	qunlock(&s->lk);
	poperror();
	free(db);
	return n;
}

/*
 * Process 1 has ended, and the machine does next: each file system
 * still attached (the root, usually) is put on the disk as an unmount
 * would, but stays attached, taking no more changes, for whatever still
 * runs until the halt (processes that outlive init have it in their
 * namespaces, and may have files in it open). The last attached goes
 * first: one attached from a file in another must commit before that
 * one stops taking writes. One being attached or detached is left be.
 */
static void
hshutdown(void)
{
	Hslot *s;
	u32 id, best;
	int i, k, n, done[Nfs];

	memset(done, 0, sizeof done);
	for(n = 0; n < Nfs; n++){
		k = -1;
		best = 0;
		qlock(&hlk);
		for(i = 0; i < Nfs; i++)
			if(!done[i] && shown(&slots[i]) && (k < 0 || slots[i].id >> 8 > best >> 8)){
				k = i;
				best = slots[i].id;
			}
		qunlock(&hlk);
		if(k < 0)
			break;
		done[k] = 1;
		s = &slots[k];
		id = best;
		qlock(&s->lk);
		if(s->fs != nil && s->id == id && !s->fs->rdonly){
			if(waserror())
				print("hearth: %s: at shutdown: %s\n", s->name, up->errstr);
			else{
				hhalt(s->fs);
				poperror();
				print("torch: hearth: %s: %s\n", s->name, s->fs->broken ? "damaged: not written" : "clean");
			}
		}
		qunlock(&s->lk);
	}
}

Dev hearthdevtab = {
	.dc = 'H',
	.name = "hearth",
	.attach = hattach,
	.walk = hwalk,
	.stat = hstat,
	.open = hopen,
	.create = hcreate1,
	.close = hclose,
	.read = hread1,
	.write = hwrite1,
	.remove = hremove1,
	.wstat = hwstat1,
	.shutdown = hshutdown,
};
