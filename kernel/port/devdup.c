#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #d, the process's own open files by name (docs/files.md, "Devices"),
 * Plan 9's dup device: a file per descriptor, named by its number.
 * Opening /fd/3 gives the open file that's descriptor 3, as dup does, on
 * a new descriptor: one offset, one mode, and nothing truncated. So a
 * program that takes a file's name can be given a pipe, which is how rc's
 * <{cmd} works.
 *
 * Each process sees its own descriptors only, whoever bound #d, so it
 * gives no process anything it hadn't got, and a sandbox keeps it. A file
 * server that opens names for others would give them its own, though, its
 * connection among them: export and rofs unmount /fd first.
 *
 * The root's qid path is 0 and descriptor n's is n+1.
 */

static char dupname[16];	/* a Dir's name, which must outlast dupgen (nothing waits between: the big lock, and dirout) */

/* descriptor fd's entry: 1, or 0 if it isn't open, or -1 if it's past the last that is */
static int
dupdir(Chan *c, int fd, Dir *dp)
{
	static u32 perm[] = {[OREAD] = 0400, [OWRITE] = 0200, [ORDWR] = 0600};
	Fgrp *f;
	Chan *fc;
	Qid q;
	int mode;

	f = up->fgrp;
	ilock(&f->l);
	if(fd > f->maxfd){
		iunlock(&f->l);
		return -1;
	}
	fc = f->fd[fd];
	mode = fc != nil ? fc->mode : 0;
	iunlock(&f->l);
	if(fc == nil)
		return 0;
	q.path = fd + 1;
	q.vers = 0;
	q.type = QTFILE;
	snprint(dupname, sizeof dupname, "%d", fd);
	devdir(c, q, dupname, 0, eve, perm[mode & 3], dp);
	return 1;
}

static int
dupgen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	Qid q;

	USED(name);
	USED(tab);
	USED(ntab);
	if(i == DEVDOTDOT){
		q.path = 0;
		q.vers = 0;
		q.type = QTDIR;
		devdir(c, q, ".", 0, eve, DMDIR|0555, dp);
		return 1;
	}
	if(c->qid.type & QTDIR)
		return dupdir(c, i, dp);
	/* a descriptor's file: itself alone, if it's still open */
	return i == 0 && dupdir(c, c->qid.path - 1, dp) == 1 ? 1 : -1;
}

static Chan*
dupattach(char *spec)
{
	return devattach('d', spec);
}

static Chan*
dupwalk(Chan *c, char *name)
{
	return devwalk(c, name, nil, 0, dupgen);
}

static int
dupstat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, nil, 0, dupgen);
}

/* the open file itself, if it was opened for as much; not to exec it, whose permission to be isn't known here */
static Chan*
dupopen(Chan *c, int omode)
{
	Chan *fc;
	int mode;

	if(c->qid.type & QTDIR)
		return devopen(c, omode, nil, 0, dupgen);
	if((omode & 3) == OEXEC)
		error(Eperm);
	mode = openmode(omode);
	fc = fdtochan(c->qid.path - 1, -1);
	if(mode != fc->mode && fc->mode != ORDWR){
		cclose(fc);
		error(Eperm);
	}
	cclose(c);
	return fc;
}

static void
dupclose(Chan *c)
{
	USED(c);
}

static long
dupread(Chan *c, void *buf, long n, vlong off)
{
	USED(off);
	if(!(c->qid.type & QTDIR))
		error(Ebadusefd);	/* never open itself: dupopen gave the file */
	return devdirread(c, buf, n, nil, 0, dupgen);
}

static long
dupwrite(Chan *c, void *buf, long n, vlong off)
{
	USED(c);
	USED(buf);
	USED(n);
	USED(off);
	error(Ebadusefd);
}

Dev dupdevtab = {
	.dc = 'd',
	.name = "dup",
	.attach = dupattach,
	.walk = dupwalk,
	.stat = dupstat,
	.open = dupopen,
	.create = devcreate,
	.close = dupclose,
	.read = dupread,
	.write = dupwrite,
	.remove = devremove,
	.wstat = devwstat,
};
