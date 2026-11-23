#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #p, the processes (docs/files.md, "Devices"): a directory per live
 * process, named by its pid, and within each the files status, ctl, note,
 * notepg, noteid and ns. status reads "name state parent memory-in-KB";
 * ctl reads the priority, the limits, the device mask and nomount, as
 * lines that written back change nothing, and takes kill, killgrp,
 * killtree, pri N, limit (docs/kernel.md, "Limits"), devmask and nomount
 * (docs/files.md, "Confining a program"); note and notepg post a note to
 * the process or to its whole note group; noteid is its note group; ns
 * reads its namespace as the binds that make it; segment its address
 * space, a line a segment.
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
	Qns,
	Qsegment,

	PQSHIFT = 4,
	PQIDX	= (1<<PQSHIFT)-1,

	Ctlmax = 256,	/* a write to ctl, note or notepg */
};

static Dirtab procfiles[] = {
	{"status",	{Qstatus, 0, QTFILE},	0,	0444},
	{"ctl",		{Qctl, 0, QTFILE},	0,	0666},
	{"note",	{Qnote, 0, QTFILE},	0,	0222},
	{"notepg",	{Qnotepg, 0, QTFILE},	0,	0222},
	{"noteid",	{Qnoteid, 0, QTFILE},	0,	0444},
	{"ns",		{Qns, 0, QTFILE},	0,	0444},
	{"segment",	{Qsegment, 0, QTFILE},	0,	0444},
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

/* the decimal number in a name (a pid, a limit), or -1 if it isn't one */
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

/* what ctl reads: lines that, written back, change nothing */
static void
ctlread(Proc *p, char *buf, int n)
{
	char mask[130], *q;

	q = mask;
	for(int dc = 1; dc < 128; dc++)
		if(p->devmask[dc/64] & (1ULL << (dc%64)))
			*q++ = dc;
	*q = 0;
	snprint(buf, n, "pri %d\nlimit procs %d\nlimit fds %d\nlimit mem none\ndevmask -%s\n%s",
		p->pri, proclimit(p), p->fdlimit, mask, p->nomount ? "nomount\n" : "");
}

/*
 * segment: a line for each segment, Plan 9's: its kind, R if it's read-only,
 * where it starts and ends, and how many hold it (processes, and for text
 * the image cache too).
 */
static void
segread(Proc *p, char *buf, int n)
{
	static char *names[] = {
	[Stext] = "Text",
	[Sdata] = "Data",
	[Sbss] = "Bss",
	[Sstack] = "Stack",
	[Sshared] = "Shared",
	};
	Segment *s;
	int k;

	k = 0;
	buf[0] = 0;
	for(int i = 0; i < Nseg; i++){
		if((s = p->seg[i]) == nil)
			continue;
		k += snprint(buf + k, n - k, "%-6s %c %016lx %016lx %4ld\n",
			names[s->type], s->type == Stext ? 'R' : ' ', s->base, s->top, s->ref.ref);
	}
}

/* devmask -xyz: take devices x, y and z away from p; - alone takes none */
static void
setdevmask(Proc *p, char *arg)
{
	u64 add[2];

	if(arg[0] != '-')
		errorf("bad devmask: %s", arg);
	add[0] = add[1] = 0;
	for(char *s = arg+1; *s != 0; s++){
		if(*s <= ' ' || *s >= 0x7f || *s == '-' || *s == '#' || *s == '/')
			errorf("bad devmask: %s", arg);
		add[*s/64] |= 1ULL << (*s%64);
	}
	if(p->kp && (add[0] | add[1]) != 0)
		errorf("bad devmask: %s: a kernel process has no use for one", arg);
	p->devmask[0] |= add[0];
	p->devmask[1] |= add[1];
}

static long
procread(Chan *c, void *buf, long n, vlong off)
{
	char tmp[KNAMELEN + 300], sbuf[Nseg*64];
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
	case Qctl:
		p = pidproc(pid);
		if(p == nil)
			error(Enoproc);
		ctlread(p, tmp, sizeof tmp);
		return readstr(off, buf, n, tmp);
	case Qns:
		p = pidproc(pid);
		if(p == nil)
			error(Enoproc);
		return nsread(p, buf, n, off);
	case Qsegment:
		p = pidproc(pid);
		if(p == nil)
			error(Enoproc);
		segread(p, sbuf, sizeof sbuf);
		return readstr(off, buf, n, sbuf);
	case Qnoteid:
		p = pidproc(pid);
		if(p == nil)
			error(Enoproc);
		return readnum(off, buf, n, p->noteid, 12);
	}
	error(Egreg);
	return 0;
}

/* split s at blanks into f, at most nf words; how many there were (nf+1 for too many) */
static int
words(char *s, char **f, int nf)
{
	int n;

	n = 0;
	for(;;){
		while(*s == ' ' || *s == '\t')
			*s++ = 0;
		if(*s == 0)
			return n;
		if(n == nf)
			return nf + 1;
		f[n++] = s;
		while(*s != 0 && *s != ' ' && *s != '\t')
			s++;
	}
}

/* one line written to ctl */
static void
ctl(Proc *p, char *line)
{
	char copy[Ctlmax], *f[4];
	int nf, v;

	kstrcpy(copy, line, sizeof copy);	/* the line as it came, for an error */
	nf = words(line, f, nelem(f));
	if(nf == 1 && strcmp(f[0], "kill") == 0)
		postnote(p, "kill");
	else if(nf == 1 && strcmp(f[0], "killgrp") == 0)
		postnotepg(p->noteid, "kill");
	else if(nf == 1 && strcmp(f[0], "killtree") == 0)
		killtree(p);
	else if(nf == 2 && strcmp(f[0], "pri") == 0){
		v = pidof(f[1]);
		if(v == p->pri)
			return;		/* as ctl reads it, a kernel process's too */
		if(p->kp || v < 0 || v > Primax)
			errorf("bad priority: %s", f[1]);
		p->pri = v;		/* one on the run queue keeps its place there until it next runs */
	}else if(nf == 3 && strcmp(f[0], "limit") == 0){
		v = pidof(f[2]);
		if(strcmp(f[1], "procs") == 0 && v >= 0)
			setproclimit(p, v);
		else if(strcmp(f[1], "fds") == 0 && v >= 0){
			if(v > p->fdlimit)
				errorf("limit fds is %d: it can be lowered, not raised", p->fdlimit);
			p->fdlimit = v;
		}else if(strcmp(f[1], "mem") == 0 && strcmp(f[2], "none") == 0)
			;		/* as it is, until commit is charged to process trees */
		else
			errorf("bad limit: %s", copy);
	}else if(nf == 2 && strcmp(f[0], "devmask") == 0)
		setdevmask(p, f[1]);
	else if(nf == 1 && strcmp(f[0], "nomount") == 0){
		if(p->kp)
			errorf("nomount: a kernel process has no use for it");
		p->nomount = 1;
	}else
		errorf("unknown control message: %s", copy);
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
			ctl(p, q);
		}
		return n;
	case Qnote:
	case Qnotepg:
		k = strlen(tmp);
		if(k > 0 && tmp[k-1] == '\n')
			tmp[--k] = 0;
		if(k > 0 && tmp[k-1] == '\r')
			tmp[k-1] = 0;
		if(idx == Qnote){
			if(postnote(p, tmp) < 0)
				error(Enotposted);
		}else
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