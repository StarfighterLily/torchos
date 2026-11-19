#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #p, the processes (docs/files.md, "Devices"): a directory per live
 * process, named by its pid, and within each the files status, ctl, note,
 * notepg and noteid. status reads "name state parent memory-in-KB"; ctl
 * takes kill; note and notepg post a note to the process or to its whole
 * note group; noteid is its note group.
 *
 * A file's qid path keeps both whose process it is and which file it is:
 * (path >> PQSHIFT) is the pid and (path & PQIDX) the file's index, so a
 * walk from the process's directory knows which process it is in and a
 * stat of the file knows it from the path alone. The device's root is
 * path 0, which no process's directory can be (pids start at 1).
 */

enum {
	Qstatus,
	Qctl,
	Qnote,
	Qnotepg,
	Qnoteid,

	PQSHIFT = 4,
	PQIDX	= (1<<PQSHIFT)-1,

	Ctlmax = 256,	/* a write to ctl, note or notepg */
};

static Dirtab procfiles[] = {
	{"status",	{Qstatus, 0, QTFILE},	0,	0444},
	{"ctl",		{Qctl, 0, QTFILE},	0,	0222},
	{"note",	{Qnote, 0, QTFILE},	0,	0222},
	{"notepg",	{Qnotepg, 0, QTFILE},	0,	0222},
	{"noteid",	{Qnoteid, 0, QTFILE},	0,	0444},
};

static Qid
fileqid(int pid, int idx)
{
	Qid q;

	q.path = ((u64)pid << PQSHIFT) | idx;
	q.vers = 0;
	q.type = QTFILE;
	return q;
}

/* the decimal pid in a name, or -1 if it isn't one */
static int
pidof(char *name)
{
	int v;

	if(name[0] < '0' || name[0] > '9')
		return -1;
	v = 0;
	for(char *p = name; *p != 0; p++){
		if(*p < '0' || *p > '9')
			return -1;
		if(v > (0x7fffffff - 9)/10)
			return -1;
		v = v*10 + (*p - '0');
	}
	return v;
}

/*
 * procgen fills dp for the device's files or directories. c is the root
 * (qid path 0), a process's directory (path is its pid), or a file (path
 * keeps both pid and file index). It answers a name (walk), the i-th
 * entry of a directory (read), or a directory's own parent (DEVDOTDOT).
 */
static int
procgen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	Proc *p;
	Qid q;
	static char pname[16];
	int pid, idx;

	USED(tab);
	USED(ntab);

	if(i == DEVDOTDOT){
		/* a file's parent is its process's directory; a directory's is the root */
		q.vers = 0;
		q.type = QTDIR;
		q.path = (c->qid.type & QTDIR) ? 0 : c->qid.path >> PQSHIFT;
		devdir(c, q, ".", 0, eve, DMDIR|0555, dp);
		return 1;
	}

	if((c->qid.type & QTDIR) == 0){
		/* a file: its pid and index are in its path */
		pid = c->qid.path >> PQSHIFT;
		idx = c->qid.path & PQIDX;
		if(idx >= (int)nelem(procfiles) || i != 0)
			return -1;
		devdir(c, c->qid, procfiles[idx].name, procfiles[idx].length, eve, procfiles[idx].perm, dp);
		return 1;
	}

	if(c->qid.path == 0){
		/* the root of #p: one directory per live process */
		if(name != nil){
			pid = pidof(name);
			p = pid < 0 ? nil : pidproc(pid);
			if(p == nil)
				return -1;
			q.path = p->pid;
			q.vers = 0;
			q.type = QTDIR;
			snprint(pname, sizeof pname, "%d", p->pid);
			devdir(c, q, pname, 0, eve, DMDIR|0555, dp);
			return 1;
		}
		pid = procnth(i);
		if(pid == 0)
			return -1;
		q.path = pid;
		q.vers = 0;
		q.type = QTDIR;
		snprint(pname, sizeof pname, "%d", pid);
		devdir(c, q, pname, 0, eve, DMDIR|0555, dp);
		return 1;
	}

	/* a process's directory: its files */
	pid = c->qid.path;
	if(name != nil){
		for(idx = 0; idx < (int)nelem(procfiles); idx++)
			if(strcmp(procfiles[idx].name, name) == 0){
				devdir(c, fileqid(pid, idx), procfiles[idx].name, procfiles[idx].length, eve, procfiles[idx].perm, dp);
				return 1;
			}
		return -1;
	}
	if(i < 0 || i >= (int)nelem(procfiles))
		return -1;
	devdir(c, fileqid(pid, i), procfiles[i].name, procfiles[i].length, eve, procfiles[i].perm, dp);
	return 1;
}

static Chan*
procattach(char *spec)
{
	return devattach('p', spec);
}

static Chan*
procwalk(Chan *c, char *name)
{
	return devwalk(c, name, nil, 0, procgen);
}

static int
procstat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, nil, 0, procgen);
}

static Chan*
procopen(Chan *c, int omode)
{
	return devopen(c, omode, nil, 0, procgen);
}

static void
procclose(Chan *c)
{
	USED(c);
}

static long
procread(Chan *c, void *buf, long n, vlong off)
{
	char tmp[KNAMELEN + 64];
	Proc *p;
	int pid, idx;

	if(c->qid.type & QTDIR)
		return devdirread(c, buf, n, nil, 0, procgen);
	pid = c->qid.path >> PQSHIFT;
	idx = c->qid.path & PQIDX;
	switch(idx){
	case Qstatus:
		p = pidproc(pid);
		if(p == nil)
			error(Enoproc);
		snprint(tmp, sizeof tmp, "%s %s %d %lu\n", p->name, procstate(p), p->parentpid, segmemsize(p));
		return readstr(off, buf, n, tmp);
	case Qnoteid:
		p = pidproc(pid);
		if(p == nil)
			error(Enoproc);
		return readnum(off, buf, n, p->noteid, 12);
	}
	error(Egreg);
	return 0;
}

static long
procwrite(Chan *c, void *buf, long n, vlong off)
{
	char tmp[Ctlmax], *q, *e;
	Proc *p;
	int pid, idx, k;

	USED(off);
	pid = c->qid.path >> PQSHIFT;
	idx = c->qid.path & PQIDX;
	p = pidproc(pid);
	if(p == nil)
		error(Enoproc);
	if(n >= Ctlmax)
		error(Etoobig);
	memmove(tmp, buf, n);
	tmp[n] = 0;

	switch(idx){
	case Qctl:
		for(q = tmp; *q != 0; q = e){
			e = strchr(q, '\n');
			if(e != nil)
				*e++ = 0;
			else
				e = q + strlen(q);
			if(*q == 0 || *q == '#')
				continue;
			k = strlen(q);
			if(k > 0 && q[k-1] == '\r')
				q[k-1] = 0;
			if(strcmp(q, "kill") == 0)
				postnote(p, "kill");
			else
				errorf("unknown control message: %s", q);
		}
		return n;
	case Qnote:
	case Qnotepg:
		k = strlen(tmp);
		if(k > 0 && tmp[k-1] == '\n')
			tmp[--k] = 0;
		if(k > 0 && tmp[k-1] == '\r')
			tmp[k-1] = 0;
		if(idx == Qnote)
			postnote(p, tmp);
		else
			postnotepg(p->noteid, tmp);
		return n;
	}
	error(Eperm);
	return 0;
}

Dev procdevtab = {
	.dc = 'p',
	.name = "proc",
	.attach = procattach,
	.walk = procwalk,
	.stat = procstat,
	.open = procopen,
	.create = devcreate,
	.close = procclose,
	.read = procread,
	.write = procwrite,
	.remove = devremove,
	.wstat = devwstat,
};