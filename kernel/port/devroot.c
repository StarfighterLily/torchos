#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #R, the boot image (docs/storage.md, "The boot image"): root.tar, the
 * module the loader put beside the kernel, served read-only from the
 * memory it was loaded into. At boot the archive is read once into a tree
 * of nodes, one per file and directory; a node's number is its qid's path,
 * and the root is node 0.
 *
 * The archive is ustar (POSIX.1-1988, as tools/mkroot.py writes it): a
 * 512-byte header per member, then its data in 512-byte blocks, ending
 * with blocks of zeros. Directories a path needs but the archive leaves
 * out are made up; anything but files and directories is skipped.
 */

typedef struct Rnode Rnode;
struct Rnode {
	char	*name;
	Rnode	*parent;
	Rnode	*child;		/* the first in the directory */
	Rnode	*sibling;
	uchar	*data;
	vlong	len;
	u32	mode;		/* 9P's: DMDIR and the permission bits */
	u32	mtime;
	int	n;		/* its number: the qid's path */
};

enum {
	Tblock	= 512,
};

static Rnode **nodes;
static int nnode, maxnode;

static Rnode*
newnode(Rnode *parent, char *name, int namelen, u32 mode)
{
	Rnode *r, **nn, **l;

	if(nnode == maxnode){
		maxnode = maxnode ? 2*maxnode : 64;
		nn = malloc(maxnode * sizeof *nn);
		if(nn == nil)
			return nil;
		memmove(nn, nodes, nnode * sizeof *nn);
		free(nodes);
		nodes = nn;
	}
	r = malloc(sizeof *r + namelen + 1);
	if(r == nil)
		return nil;
	r->name = (char*)(r + 1);
	memmove(r->name, name, namelen);
	r->name[namelen] = 0;
	r->mode = mode;
	r->n = nnode;
	nodes[nnode++] = r;
	r->parent = parent != nil ? parent : r;
	if(parent != nil){
		/* kept in the archive's order, which mkroot sorts */
		for(l = &parent->child; *l != nil; l = &(*l)->sibling)
			;
		*l = r;
	}
	return r;
}

static Rnode*
lookup(Rnode *dir, char *name, int namelen)
{
	Rnode *r;

	for(r = dir->child; r != nil; r = r->sibling)
		if((int)strlen(r->name) == namelen && memcmp(r->name, name, namelen) == 0)
			return r;
	return nil;
}

static u64
octal(uchar *p, int n)
{
	u64 v;

	v = 0;
	while(n > 0 && *p == ' ')
		p++, n--;
	while(n > 0 && *p >= '0' && *p <= '7'){
		v = v*8 + (*p++ - '0');
		n--;
	}
	return v;
}

static int
checksum(uchar *h)
{
	u64 sum;

	sum = 0;
	for(int i = 0; i < Tblock; i++)
		sum += i >= 148 && i < 156 ? ' ' : h[i];
	return sum == octal(h + 148, 8);
}

/* add one member: its path, made of directories that exist or are made on the way; -1 if it can't be */
static int
addmember(char *path, int dir, uchar *data, vlong len, u32 mode, u32 mtime)
{
	Rnode *d, *r;
	char *p;
	int n, last;

	d = nodes[0];
	p = path;
	for(;;){
		while(*p == '/')
			p++;
		if(*p == 0)
			return 0;		/* the root itself, or a path ending in '/' already done */
		for(n = 0; p[n] != 0 && p[n] != '/'; n++)
			;
		if(n == 1 && p[0] == '.'){
			p++;
			continue;
		}
		if(n > Maxelem || (n == 2 && p[0] == '.' && p[1] == '.'))
			return -1;
		last = p[n] == 0;
		for(int i = n; !last && p[i] == '/'; i++)
			last = p[i+1] == 0;
		r = lookup(d, p, n);
		if(last){
			if(r == nil)
				r = newnode(d, p, n, dir ? DMDIR|(mode & 0555) : mode & 0555);
			else if(dir != ((r->mode & DMDIR) != 0))
				return -1;
			if(r == nil)
				return -1;
			if(!dir){
				r->data = data;
				r->len = len;
			}
			r->mtime = mtime;
			return 0;
		}
		if(r == nil)
			r = newnode(d, p, n, DMDIR|0555);
		if(r == nil || !(r->mode & DMDIR))
			return -1;
		d = r;
		p += n;
	}
}

static void
rootreset(void)
{
	Module *mod;
	uchar *p, *end, *h;
	char path[Maxpath+1];
	vlong len;
	int type, n, bad;

	mod = nil;
	for(int i = 0; i < bootinfo->nmods; i++){
		n = strlen(bootinfo->mods[i].name);
		if(n >= 8 && strcmp(bootinfo->mods[i].name + n - 8, "root.tar") == 0)
			mod = &bootinfo->mods[i];
	}
	if(newnode(nil, "/", 1, DMDIR|0555) == nil)
		panic("#R: no memory");
	if(mod == nil){
		print("torch: #R: no root.tar among the modules\n");
		return;
	}
	p = mod->va;
	end = p + mod->len;
	bad = 0;
	while(p + Tblock <= end){
		h = p;
		if(h[0] == 0)
			break;			/* the blocks of zeros at the end */
		if(!checksum(h)){
			print("torch: #R: a bad header at %ld: the rest of root.tar is ignored\n", (long)(h - (uchar*)mod->va));
			break;
		}
		len = octal(h + 124, 12);
		type = h[156];
		p += Tblock;
		if(len < 0 || len > end - p){
			print("torch: #R: a member runs past the end of root.tar\n");
			break;
		}
		/* ustar: prefix[155] at 345, then '/', then name[100] */
		n = 0;
		if(h[345] != 0){
			while(n < 155 && h[345+n] != 0){
				path[n] = h[345+n];
				n++;
			}
			path[n++] = '/';
		}
		for(int i = 0; i < 100 && h[i] != 0; i++)
			path[n++] = h[i];
		path[n] = 0;
		if(type == '0' || type == 0 || type == '5'){
			if(addmember(path, type == '5', p, len, octal(h + 100, 8), octal(h + 136, 12)) < 0)
				bad++;
		}
		p += (len + Tblock-1) & ~(vlong)(Tblock-1);
	}
	print("torch: #R: %d files from %s, %llu bytes%s\n", nnode, mod->name, mod->len, bad ? ", some refused" : "");
}

static int
rootgen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	Rnode *d, *r;
	Qid q;

	USED(tab);
	USED(ntab);
	d = nodes[c->qid.path];
	if(i == DEVDOTDOT)
		r = d->parent;
	else if(name != nil)
		r = lookup(d, name, strlen(name));
	else
		for(r = d->child; r != nil && i > 0; r = r->sibling)
			i--;
	if(r == nil)
		return -1;
	q.path = r->n;
	q.vers = 0;
	q.type = (r->mode & DMDIR) ? QTDIR : QTFILE;
	devdir(c, q, r->name, r->len, eve, r->mode, dp);
	dp->atime = dp->mtime = r->mtime;
	return 1;
}

static Chan*
rootattach(char *spec)
{
	return devattach('R', spec);
}

static Chan*
rootwalk(Chan *c, char *name)
{
	return devwalk(c, name, nil, 0, rootgen);
}

static int
rootstat(Chan *c, uchar *db, int n)
{
	Rnode *r;
	Dir d;
	uint k;

	r = nodes[c->qid.path];
	devdir(c, c->qid, r->name, r->len, eve, r->mode, &d);
	d.atime = d.mtime = r->mtime;
	k = convD2M(&d, db, n);
	if(k == 0)
		error(Eshortstat);
	return k;
}

static Chan*
rootopen(Chan *c, int omode)
{
	Rnode *r;

	r = nodes[c->qid.path];
	if((omode & 3) != OREAD && (omode & 3) != OEXEC)
		error(Erdonly);
	if(omode & OTRUNC)
		error(Erdonly);
	if((omode & 3) == OEXEC && (!(r->mode & 0100) || (r->mode & DMDIR)))
		error(Eperm);
	if(!(r->mode & 0400))
		error(Eperm);
	return devopen(c, omode, nil, 0, devgen);
}

static void
rootclose(Chan *c)
{
	USED(c);
}

static long
rootread(Chan *c, void *buf, long n, vlong off)
{
	Rnode *r;

	r = nodes[c->qid.path];
	if(r->mode & DMDIR)
		return devdirread(c, buf, n, nil, 0, rootgen);
	if(off < 0 || off >= r->len)
		return 0;
	if(off + n > r->len)
		n = r->len - off;
	memmove(buf, r->data + off, n);
	return n;
}

static long
rootwrite(Chan *c, void *buf, long n, vlong off)
{
	USED(c);
	USED(buf);
	USED(n);
	USED(off);
	error(Erdonly);
}

/* nothing on the boot image changes: making, removing or restating a file says why, as writing does */
static void
rootcreate(Chan *c, char *name, int mode, u32 perm)
{
	USED(c);
	USED(name);
	USED(mode);
	USED(perm);
	error(Erdonly);
}

static void
rootremove(Chan *c)
{
	USED(c);
	error(Erdonly);
}

static int
rootwstat(Chan *c, uchar *db, int n)
{
	USED(c);
	USED(db);
	USED(n);
	error(Erdonly);
}

Dev rootdevtab = {
	.dc = 'R',
	.name = "root",
	.reset = rootreset,
	.attach = rootattach,
	.walk = rootwalk,
	.stat = rootstat,
	.open = rootopen,
	.create = rootcreate,
	.close = rootclose,
	.read = rootread,
	.write = rootwrite,
	.remove = rootremove,
	.wstat = rootwstat,
};
