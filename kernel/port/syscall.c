#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * System calls (docs/abi.md, "The calls"): the table by number, and each
 * call's checking of what the program passed before the work is done by
 * the k* functions the kernel uses itself. Arguments arrive as six 64-bit
 * words; one the library declares int is cast, since the calling
 * convention leaves a 32-bit argument's upper half undefined.
 *
 * Calls not built yet fail with Enotyet: fauth.
 *
 * A call is made with the big lock held, unless it's one of nobig's, which
 * have locks of their own for all they touch (docs/kernel.md, "Locks");
 * pread and pwrite take it for a device that hasn't (rw). Whether up has it
 * at the end is as may be: the architecture's code lets it go.
 */

typedef long Syscall(u64*);

enum {
	Maxexecargs = 1*MB,
	Maxstat	= 64*KB + 2,	/* a stat record, whose size is 16 bits */
};

static long
sysopen(u64 *a)
{
	return kopen(validname(a[0]), (int)a[1]);
}

static long
syscreate(u64 *a)
{
	return kcreate(validname(a[0]), (int)a[1], (u32)a[2]);
}

static long
sysclose(u64 *a)
{
	return kclose((int)a[0]);
}

static long
syspread(u64 *a)
{
	if((long)a[2] < 0)
		error(Ebadarg);
	validaddr(a[1], a[2], 1);
	return kpread((int)a[0], (void*)a[1], a[2], a[3]);
}

static long
syspwrite(u64 *a)
{
	if((long)a[2] < 0)
		error(Ebadarg);
	validaddr(a[1], a[2], 0);
	return kpwrite((int)a[0], (void*)a[1], a[2], a[3]);
}

static long
sysseek(u64 *a)
{
	return kseek((int)a[0], a[1], (int)a[2]);
}

static long
sysremove(u64 *a)
{
	return kremove(validname(a[0]));
}

static long
sysstat(u64 *a)
{
	if((int)a[2] < 0)
		error(Ebadarg);
	validaddr(a[1], (int)a[2], 1);
	return kstat(validname(a[0]), (uchar*)a[1], (int)a[2]);
}

static long
sysfstat(u64 *a)
{
	if((int)a[2] < 0)
		error(Ebadarg);
	validaddr(a[1], (int)a[2], 1);
	return kfstat((int)a[0], (uchar*)a[1], (int)a[2]);
}

static long
sysdup(u64 *a)
{
	return kdup((int)a[0], (int)a[1]);
}

static long
syschdir(u64 *a)
{
	return kchdir(validname(a[0]));
}

static long
sysfd2path(u64 *a)
{
	if((int)a[2] <= 0)
		error(Ebadarg);
	validaddr(a[1], (int)a[2], 1);
	return kfd2path((int)a[0], (char*)a[1], (int)a[2]);
}

static long
syspipe(u64 *a)
{
	int fd[2];

	validaddr(a[0], sizeof fd, 1);
	kpipe(fd);
	memmove((void*)a[0], fd, sizeof fd);
	return 0;
}

static long
sysrfork(u64 *a)
{
	return krfork((int)a[0]);
}

/*
 * exec: the name and arguments copied in before anything else, since the
 * memory they're in is about to go.
 */
static long
sysexec(u64 *a)
{
	char *volatile buf, **volatile argv;
	char *p, *s, **uargv;
	usize n, used;
	int argc;

	buf = nil;
	argv = nil;
	if(waserror()){
		free(buf);
		free(argv);
		nexterror();
	}
	buf = malloc(Maxexecargs + Maxpath + 1);
	if(buf == nil)
		error(Enomem);
	s = validname(a[0]);
	n = strlen(s) + 1;
	memmove(buf, s, n);
	used = n;
	argc = 0;
	uargv = (char**)a[1];
	for(;;){
		validaddr((uintptr)(uargv + argc), sizeof(char*), 0);
		if(uargv[argc] == nil)
			break;
		argc++;
		if((argc+1) * sizeof(char*) > Maxexecargs)
			error(Etoobig);
	}
	argv = malloc((argc+1) * sizeof argv[0]);
	if(argv == nil)
		error(Enomem);
	for(int i = 0; i < argc; i++){
		s = (char*)uargv[i];
		validaddr((uintptr)s, 1, 0);
		p = buf + used;
		for(;;){
			if(((uintptr)s & (PGSIZE-1)) == 0)
				validaddr((uintptr)s, 1, 0);	/* into the next page */
			if(used >= Maxexecargs + Maxpath)
				error(Etoobig);
			if((buf[used++] = *s++) == 0)
				break;
		}
		argv[i] = p;
	}
	argv[argc] = nil;
	kexec(buf, argv, argc);
	poperror();
	free(buf);
	free(argv);
	return uregresult(up->ureg);	/* the new program's: on AArch64 the result register is argc's */
}

static long
sysexits(u64 *a)
{
	char msg[ERRMAX];
	char *s;

	msg[0] = 0;
	if(a[0] != 0 && !waserror()){
		s = validname(a[0]);
		kstrcpy(msg, s, sizeof msg);
		poperror();
	}
	pexit(msg);
}

static long
sysawait(u64 *a)
{
	if((int)a[1] < 0)
		error(Ebadarg);
	validaddr(a[0], (int)a[1], 1);
	return kawait((char*)a[0], (int)a[1]);
}

/* swap the caller's buffer with the error string, as Plan 9's errstr does */
static long
syserrstr(u64 *a)
{
	char tmp[ERRMAX], *buf;
	uint n;

	n = (uint)a[1];
	if(n == 0)
		return 0;
	if(n > ERRMAX)
		n = ERRMAX;
	validaddr(a[0], n, 1);
	buf = (char*)a[0];
	memmove(tmp, up->errstr, ERRMAX);
	for(uint i = 0; i < n && i < ERRMAX-1; i++){
		up->errstr[i] = buf[i];
		if(buf[i] == 0)
			break;
	}
	up->errstr[n < ERRMAX ? n : ERRMAX-1] = 0;
	up->errstr[ERRMAX-1] = 0;
	kstrcpy(buf, tmp, n);
	return 0;
}

static long
syssleep(u64 *a)
{
	long ms;

	ms = (long)a[0];
	if(ms <= 0){
		yield();
		return 0;
	}
	up->psstate = "Sleep";
	if(waserror()){
		up->psstate = nil;
		nexterror();
	}
	tsleep(&up->sleepr, return0, nil, ms);
	poperror();
	up->psstate = nil;
	return 0;
}

static long
sysnsec(u64 *a)
{
	USED(a);
	return nsec();
}

/* move the end of BSS; Plan 9's brk takes the new end and returns 0 */
static long
sysbrk(u64 *a)
{
	Segment *s, *t;
	uintptr top;

	s = up->seg[Sbss];
	if(s == nil || a[0] < s->base)
		error(Ebadarg);
	top = PGROUND(a[0]);
	if(top < a[0] || top > USEGTOP)
		error(Enomem);
	qlock(&s->lk);		/* shared with RFMEM, another may be faulting in it */
	if(waserror()){
		qunlock(&s->lk);
		nexterror();
	}
	/* with the lock, which may have been waited for: another may have attached a segment meanwhile */
	for(int i = 0; i < Nseg; i++)
		if((t = up->seg[i]) != nil && t != s && t->base < top && t->top > s->base)
			error(Enomem);		/* would run into another segment */
	if(s->ref.ref > 1 && top > s->top && segclash(s, s->base, top))
		error(Enomem);		/* or into one of a process sharing it (RFMEM) */
	segresize(s, top);
	poperror();
	qunlock(&s->lk);
	return 0;
}

/* segattach returns the address, nil (the library's -1 made nil) if it fails */
static long
syssegattach(u64 *a)
{
	return ksegattach((int)a[0], validname(a[1]), a[2], a[3]);
}

static long
syssegdetach(u64 *a)
{
	ksegdetach(a[0]);
	return 0;
}

static long
syssegfree(u64 *a)
{
	ksegfree(a[0], a[1]);
	return 0;
}

static long
sysrendezvous(u64 *a)
{
	return krendezvous(a[0], a[1]);
}

/* a semaphore is a long, aligned, in memory the program may write */
static long*
semaddr(u64 va)
{
	if(va & (sizeof(long)-1))
		error(Ebadarg);
	validaddr(va, sizeof(long), 1);
	return (long*)va;
}

static long
syssemacquire(u64 *a)
{
	return ksemacquire(semaddr(a[0]), (int)a[1] != 0, 0);
}

/* tsemacquire(addr, ms): 1 if taken, 0 if ms passed first; ms 0 or less doesn't wait */
static long
systsemacquire(u64 *a)
{
	long ms;

	ms = (long)a[1];
	return ksemacquire(semaddr(a[0]), ms > 0, ms);
}

static long
syssemrelease(u64 *a)
{
	long *addr;

	addr = semaddr(a[0]);
	if((long)a[1] < 0)
		error(Ebadarg);
	return ksemrelease(addr, (long)a[1]);
}

static long
sysnotify(u64 *a)
{
	if(a[0] != 0)
		validaddr(a[0], 1, 0);
	up->notify = a[0];
	return 0;
}

static long
sysnoted(u64 *a)
{
	char note[NOTEMAX];

	if(!up->notified)
		error(Enotnoted);
	switch((int)a[0]){
	case NCONT:
		popnote(up->ureg, up->noteureg);
		fpurestore(up->fpnote);		/* as they were when the note came */
		up->notified = 0;
		return uregresult(up->ureg);	/* what the call returns becomes the result register: keep the restored one */
	case NDFLT:
		kstrcpy(note, up->lastnote, sizeof note);
		pexit(note);
	}
	error(Ebadarg);
}

static void
alarmed(void *v)
{
	postnote(v, "alarm");
}

/* post the note alarm in ms; 0 cancels. What was left of the one before */
static long
sysalarm(u64 *a)
{
	u64 now, left;
	long ms;

	ms = (long)a[0];
	now = archns();
	left = 0;
	if(up->alarm.queued && up->alarm.when > now)
		left = (up->alarm.when - now + 999999) / 1000000;
	timerdel(&up->alarm);
	if(ms > 0){
		up->alarm.when = now + (u64)ms*1000000;
		up->alarm.f = alarmed;
		up->alarm.arg = up;
		timeradd(&up->alarm);
	}
	return left;
}

static long
sysbind(u64 *a)
{
	char *new, *old;

	new = validname(a[0]);
	old = validname(a[1]);
	return kbind(new, old, (int)a[2]);
}

/* wstat's record, copied before it's checked: the program may change its own */
static long
wstatcopy(u64 *a, int isfd)
{
	uchar *volatile k;
	int n, r;

	n = (int)a[2];
	if(n < 0)
		error(Ebadarg);
	if(n > Maxstat)
		error(Ebadstat);
	validaddr(a[1], n, 0);
	k = malloc(n);
	if(k == nil)
		error(Enomem);
	if(waserror()){
		free(k);
		nexterror();
	}
	memmove(k, (uchar*)a[1], n);
	r = isfd ? kfwstat((int)a[0], k, n) : kwstat(validname(a[0]), k, n);
	poperror();
	free(k);
	return r;
}

static long
syswstat(u64 *a)
{
	return wstatcopy(a, 0);
}

static long
sysfwstat(u64 *a)
{
	return wstatcopy(a, 1);
}

static long
sysmount(u64 *a)
{
	char *old, *s, spec[Maxelem+1];

	old = validname(a[2]);
	spec[0] = 0;
	if(a[4] != 0){
		s = validname(a[4]);
		if(strlen(s) > Maxelem)
			error(Etoolong);
		kstrcpy(spec, s, sizeof spec);
	}
	return kmount((int)a[0], (int)a[1], old, (int)a[3], spec);
}

/*
 * Agree a 9P connection's version and message size before mount does:
 * the version string is given in buf and the one agreed comes back in
 * it; the result is its length. 0 for bufsize is the kernel's choice.
 */
static long
sysfversion(u64 *a)
{
	char v[16];
	Chan *c;
	long n;

	n = (int)a[3];
	if((int)a[1] < 0 || n <= 0)
		error(Ebadarg);
	validaddr(a[2], n, 1);
	if(n < 6 || memcmp((char*)a[2], "9P2000", 6) != 0 || (n > 6 && ((char*)a[2])[6] != 0 && ((char*)a[2])[6] != '.'))
		error(Eversion);
	c = fdtochan((int)a[0], -1);
	if(waserror()){
		cclose(c);
		nexterror();
	}
	if(c->mode != ORDWR || !(c->flag & COPEN))
		error(Ebadusefd);
	mntversion(c, (u32)a[1], v);
	poperror();
	cclose(c);
	if((long)strlen(v) > n)
		error(Ebadarg);
	memmove((char*)a[2], v, strlen(v));
	return strlen(v);
}

static long
sysunmount(u64 *a)
{
	char *new, *old;

	new = a[0] != 0 ? validname(a[0]) : nil;
	old = validname(a[1]);
	return kunmount(new, old);
}

static long
sysnotyet(u64 *a)
{
	USED(a);
	error(Enotyet);
}

static Syscall *systab[] = {
	[1] = sysopen,
	[2] = syscreate,
	[3] = sysclose,
	[4] = syspread,
	[5] = syspwrite,
	[6] = sysseek,
	[7] = sysremove,
	[8] = sysstat,
	[9] = sysfstat,
	[10] = syswstat,
	[11] = sysfwstat,
	[12] = sysdup,
	[13] = syspipe,
	[14] = syschdir,
	[15] = sysfd2path,
	[16] = sysbind,
	[17] = sysmount,
	[18] = sysunmount,
	[19] = sysfversion,
	[20] = sysnotyet,	/* fauth */
	[21] = sysrfork,
	[22] = sysexec,
	[23] = sysexits,
	[24] = sysawait,
	[25] = syserrstr,
	[26] = sysnotify,
	[27] = sysnoted,
	[28] = syssleep,
	[29] = sysalarm,
	[30] = sysnsec,
	[31] = sysbrk,
	[32] = syssegattach,
	[33] = syssegdetach,
	[34] = syssegfree,
	[35] = sysrendezvous,
	[36] = syssemacquire,
	[37] = systsemacquire,
	[38] = syssemrelease,
};

static uchar nobig[nelem(systab)] = {
	[4] = 1,	/* pread */
	[5] = 1,	/* pwrite */
	[25] = 1,	/* errstr */
	[28] = 1,	/* sleep */
	[29] = 1,	/* alarm */
	[30] = 1,	/* nsec */
	[35] = 1,	/* rendezvous */
	[36] = 1,	/* semacquire */
	[37] = 1,	/* tsemacquire */
	[38] = 1,	/* semrelease */
};

long
dosyscall(u64 n, u64 *a)
{
	long r;

	if(waserror()){
		freenames();
		return -1;
	}
	if(n >= nelem(systab) || !nobig[n])
		biglock();
	if(n == 0 || n >= nelem(systab) || systab[n] == nil){
		postnote(up, "sys: bad sys call");
		error(Ebadsys);
	}
	r = systab[n](a);
	poperror();
	freenames();
	return r;
}

/* take the oldest note off the queue */
static void
popnote1(char *note)
{
	int s;

	s = splhi();
	ilock(&up->rlock);
	kstrcpy(note, up->note[0], NOTEMAX);
	up->nnote--;
	memmove(up->note[0], up->note[1], up->nnote * NOTEMAX);
	if(up->nnote == 0)
		up->notepending = 0;
	iunlock(&up->rlock);
	splx(s);
}

/*
 * The way back to user mode, after every system call and every trap from
 * user mode. A note is taken: by the process's handler if it has one and
 * isn't in it already, else by the end of the process; kill can't be
 * caught, and isn't queued (postnote). A slice that's over lets the next
 * process run. Tos is brought up to date. First, if the machine has been
 * too busy to idle, it may paint the console's screen (cons.c).
 *
 * The big lock is taken, if it isn't held, and let go. Interrupts are off at the end and stay
 * off: a note posted after the last look at what's due brings an interrupt
 * from the CPU that posted it, taken as the process gets to user mode.
 */
static void
uret1(Ureg *u)
{
	char note[NOTEMAX];
	Tos *t;

	m->uretdue = 0;
	if(consdue == Cpaintnow){
		/* not in the kernel's way: a slow screen takes a while, and has a lock of its own */
		bigunlock();
		consflush(Cpaint);	/* it may let others run */
		biglock();
	}
	if(up->killed)
		pexit("kill");
	if(up->nnote > 0 && !up->notified){
		popnote1(note);
		if(up->notify == 0)
			pexit(note);
		kstrcpy(up->lastnote, note, NOTEMAX);
		if(waserror())
			pexit(note);		/* a stack the handler can't run on */
		up->noteureg = pushnote(u, up->lastnote, up->notify);
		poperror();
		fpusave(up->fpnote);
		up->notified = 1;
	}
	if(m->needsched){
		m->needsched = 0;
		sched();
		if(up->killed)
			pexit("kill");	/* killed while it waited to run: not one more instruction */
	}
	if(up->tos != 0 && !waserror()){
		t = (Tos*)up->tos;
		t->pid = up->pid;
		t->kcycles = up->kticks * (cyclefreq / HZ);
		t->ucycles = (up->cputicks - up->kticks) * (cyclefreq / HZ);
		poperror();
	}
}

int
uretdue(void)
{
	return m->uretdue || m->needsched || up->killed || (up->nnote > 0 && !up->notified);
}

void
uret(Ureg *u)
{
	splhi();
	while(uretdue()){
		spllo();
		if(!up->big)
			biglock();
		uret1(u);
		splhi();
	}
	if(up->big)
		bigunlock();
}
