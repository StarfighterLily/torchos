#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #t, the serial lines (docs/files.md, "Serial lines"). Line N has
 *
 *	eiaN		its bytes, as they come and go
 *	eiaNctl		its speed and format, a word a command: b115200 l8 pn s1
 *	eiaNstatus	what has come and gone, and gone wrong
 *	eiaNcons	the same line as a terminal: the line discipline's (tty.c)
 *	eiaNconsctl	that terminal's settings, as the console's consctl
 *
 * The bytes and the terminal aren't open at the same time: what came would
 * go to one or the other by chance. The line the console is on gives
 * neither, since the console has it; its ctl and status work, and its
 * consctl is the console's.
 *
 * A driver gives a Uart for each line there is (uartadd), calls uartin with
 * each byte that comes, and takes what's to be sent with uartout when the
 * hardware has room. What's sent waits in a ring and goes by interrupt, so a
 * slow line holds up whoever writes to it and nobody else. Only the
 * console's output is different: the kernel has to be able to print with
 * interrupts off, so its driver sends that itself (consadd).
 */

enum {
	Qdir,
	Qdata,
	Qctl,
	Qstatus,
	Qcons,
	Qconsctl,
	Nfile	= 5,		/* a line's */
	Maxuart	= 8,

	Stuckms	= 5000,		/* a line that sends nothing for so long has stopped */
	Endms	= 1000,		/* what's still to go when the machine ends is waited for this long */
	Chunk	= 256,
};

static Uart *uarts[Maxuart];
static int nuart;
static Dirtab uartdir[1 + Maxuart*Nfile] = {
	{".",	{Qdir, 0, QTDIR},	0,	DMDIR|0555},
};

/* at boot: a line there is, its driver's fields, n and fmt set; console if the console is on it */
void
uartadd(Uart *u)
{
	static char *files[Nfile] = {"", "ctl", "status", "cons", "consctl"};
	static u32 perms[Nfile] = {0660, 0660, 0440, 0660, 0660};
	Dirtab *d;

	if(nuart == Maxuart)
		return;
	for(int i = 0; i < Nfile; i++){
		d = &uartdir[1 + nuart*Nfile + i];
		snprint(d->name, sizeof d->name, "eia%d%s", u->n, files[i]);
		d->qid.path = nuart<<4 | (Qdata + i);
		d->perm = perms[i];
	}
	if(u->console)
		u->tty = constty;
	uarts[nuart++] = u;
}

/* a byte has come: at interrupt level */
void
uartin(Uart *u, uchar b)
{
	u->in++;
	if(u->console || u->nterm > 0){
		ttyserial(u->console ? constty : u->tty, b);	/* the console's may come before uartadd */
		return;
	}
	ilock(&u->l);
	if(u->nraw > 0){
		if(u->iw - u->ir < Uartin)
			u->ibuf[u->iw++ % Uartin] = b;
		else
			u->dropped++;
	}
	iunlock(&u->l);
	wakeup(&u->irz);
}

/* the next byte to send, or -1; u->l is held */
int
uartout(Uart *u)
{
	int b;

	if(u->or == u->ow)
		return -1;
	b = u->obuf[u->or++ % Uartout];
	u->out++;
	if(u->ow - u->or == Uartout/2 || u->ow == u->or)
		wakeup(&u->orz);
	return b;
}

/* half the ring, so a writer isn't woken for each byte */
static int
room(void *a)
{
	Uart *u;

	u = a;
	return u->ow - u->or <= Uartout/2;
}

static int
drained(void *a)
{
	Uart *u;

	u = a;
	return u->ow == u->or;
}

static int
came(void *a)
{
	Uart *u;

	u = a;
	return u->ir != u->iw;
}

/*
 * Wait for room, which wl's holder does: 0 if the line has sent nothing for
 * Stuckms. With keep a note doesn't end the wait, but tsleepkeep has then
 * taken note of it for us: whoever sleeps next has to hear that one waits.
 */
static int
waitroom(Uart *u, int keep)
{
	u64 since;
	uint was;
	int ok;

	was = u->or;
	since = archns();
	while(!(ok = room(u))){
		if(u->or != was){
			was = u->or;
			since = archns();
		}else if(archns() - since > (u64)Stuckms*1000000)
			break;
		if(keep)
			tsleepkeep(&u->orz, room, u, Stuckms);
		else
			tsleep(&u->orz, room, u, Stuckms);
	}
	if(keep){
		ilock(&up->rlock);
		if(up->nnote > 0)
			up->notepending = 1;
		iunlock(&up->rlock);
	}
	return ok;
}

/*
 * s, in the kernel's memory, sent. Nothing ends a line discipline's echo
 * but the line having stopped (keep): a note in the middle of it would leave
 * the line being edited half changed. A write is ended by a note, and fails
 * if the line has stopped.
 */
static void
put(Uart *u, char *s, int n, int keep)
{
	qlock(&u->wl);
	if(waserror()){
		qunlock(&u->wl);
		nexterror();
	}
	while(n > 0){
		ilock(&u->l);
		for(; n > 0 && u->ow - u->or < Uartout; n--)
			u->obuf[u->ow++ % Uartout] = *s++;
		u->start(u);
		iunlock(&u->l);
		if(n > 0 && !waitroom(u, keep)){
			if(keep)
				break;
			error("the line has stopped");
		}
	}
	poperror();
	qunlock(&u->wl);
}

/* the same as a terminal's: a new line is a return too */
static void
termput(Uart *u, char *s, int n, int keep)
{
	char buf[2*64];
	int k;

	while(n > 0){
		for(k = 0; n > 0 && k < (int)sizeof buf - 1; n--){
			if(*s == '\n')
				buf[k++] = '\r';
			buf[k++] = *s++;
		}
		u->col = colafter(u->col, buf, k);
		put(u, buf, k, keep);
	}
}

static void
echoed(void *arg, char *s, int n)
{
	termput(arg, s, n, 1);
}

static Uart*
uartof(Chan *c)
{
	return uarts[c->qid.path >> 4];
}

static Chan*
uartattach(char *spec)
{
	return devattach('t', spec);
}

static Chan*
uartwalk(Chan *c, char *name)
{
	return devwalk(c, name, uartdir, 1 + nuart*Nfile, devgen);
}

static int
uartstat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, uartdir, 1 + nuart*Nfile, devgen);
}

static Chan*
uartopen(Chan *c, int omode)
{
	Uart *u;
	int kind, busy;

	c = devopen(c, omode, uartdir, 1 + nuart*Nfile, devgen);
	kind = c->qid.path & 0xf;
	if(kind != Qdata && kind != Qcons && kind != Qconsctl)
		return c;
	u = uartof(c);
	if(u->console && kind == Qconsctl)
		return c;	/* not counted: the console is always open */
	c->flag &= ~COPEN;
	if(u->console)
		error(Einuse);
	/* once made it's kept: a terminal's history is there for the next to use it */
	if(kind != Qdata && u->tty == nil && (u->tty = ttyalloc(echoed, u, &u->col)) == nil)
		error(Enomem);
	ilock(&u->l);
	if(kind == Qdata){
		if((busy = u->nterm > 0) == 0 && u->nraw++ == 0)
			u->ir = u->iw;
	}else{
		if((busy = u->nraw > 0) == 0 && u->nterm == 0)
			ttyflush(u->tty);
		if(!busy)
			u->nterm++;
	}
	iunlock(&u->l);
	if(busy)
		error(Einuse);
	c->flag |= COPEN;
	if(kind == Qcons && c->mode != OWRITE)
		ttyopen(u->tty);
	return c;
}

static void
uartclose(Chan *c)
{
	Uart *u;
	int kind;

	kind = c->qid.path & 0xf;
	if(!(c->flag & COPEN) || (kind != Qdata && kind != Qcons && kind != Qconsctl))
		return;
	u = uartof(c);
	if(u->console)
		return;
	ilock(&u->l);
	if(kind == Qdata)
		u->nraw--;
	else
		u->nterm--;
	iunlock(&u->l);
}

/* the last close of a file opened ORCLOSE comes here instead */
static void
uartremove(Chan *c)
{
	uartclose(c);
	error(Eperm);
}

static long
rawread(Uart *u, char *buf, long n)
{
	char tmp[Chunk];
	long k;

	qlock(&u->rl);
	if(waserror()){
		qunlock(&u->rl);
		nexterror();
	}
	while(!came(u))
		sleep(&u->irz, came, u);
	ilock(&u->l);
	for(k = 0; k < n && k < Chunk && u->ir != u->iw; k++)
		tmp[k] = u->ibuf[u->ir++ % Uartin];
	iunlock(&u->l);
	poperror();
	qunlock(&u->rl);
	memmove(buf, tmp, k);	/* the user's memory, touched with no lock held */
	return k;
}

static long
uartread(Chan *c, void *buf, long n, vlong off)
{
	char tmp[256];
	Uart *u;
	int k;

	if(c->qid.type & QTDIR)
		return devdirread(c, buf, n, uartdir, 1 + nuart*Nfile, devgen);
	u = uartof(c);
	switch(c->qid.path & 0xf){
	case Qdata:
		return n > 0 ? rawread(u, buf, n) : 0;
	case Qcons:
		return ttyread(u->tty, buf, n);
	case Qconsctl:
		ttyctlread(u->tty, tmp, sizeof tmp);
		return ctlread(c, buf, n, off, tmp, ttyhelp);
	case Qctl:
		k = u->fmt.baud > 0 ? snprint(tmp, sizeof tmp, "b%d\n", u->fmt.baud) : snprint(tmp, sizeof tmp, "# the speed isn't known\n");
		snprint(tmp + k, sizeof tmp - k, "l%d\np%c\ns%d\n", u->fmt.bits, u->fmt.parity, u->fmt.stop);
		return ctlread(c, buf, n, off, tmp, "bspeed\nl5|l6|l7|l8\npn|pe|po\ns1|s2\n");
	case Qstatus:
		k = snprint(tmp, sizeof tmp, "in %llu\nout %llu\ndropped %llu\noverrun %llu\nframing %llu\nparity %llu\nbreak %llu\nsignals",
			u->in, u->out, u->dropped, u->overrun, u->framing, u->parity, u->breaks);
		u->signals(u, tmp + k, sizeof tmp - k - 1);
		k = strlen(tmp);
		tmp[k++] = '\n';
		tmp[k] = 0;
		return readstr(off, buf, n, tmp);
	}
	error(Egreg);
}

/*
 * Wait for what has been written to have gone: the ring emptied, and then
 * as long as what the hardware may still have (a FIFO of 32 at most, and
 * the byte it's sending) takes.
 */
static void
drain(Uart *u)
{
	uint was;

	do{
		was = u->or;
		tsleep(&u->orz, drained, u, Stuckms);
	}while(!drained(u) && u->or != was);
	waitms(1 + 33*12*1000 / (u->fmt.baud > 0 ? u->fmt.baud : 9600));
}

static void
uartctl(void *arg, int nf, char **f, char *line)
{
	Uartfmt fmt;
	Uart *u;
	char *p;
	int v, r, s;

	u = arg;
	p = f[0] + 1;
	v = 0;
	for(; *p >= '0' && *p <= '9' && v < 100000000; p++)
		v = v*10 + (*p - '0');
	s = 0;
	if(nf == 1 && p > f[0] + 1 && *p == 0)
		s = f[0][0];
	else if(nf == 1 && f[0][0] == 'p' && f[0][1] != 0 && f[0][2] == 0)
		s = 'p';
	if(!((s == 'b' && v > 0) || (s == 'l' && v >= 5 && v <= 8) || (s == 's' && (v == 1 || v == 2))
	|| (s == 'p' && strchr("neo", f[0][1]) != nil)))
		errorf("unknown control message: %s", line);

	/* one change at a time, to the settings as the last one left them, and nothing written meanwhile */
	qlock(&u->wl);
	if(waserror()){
		qunlock(&u->wl);
		nexterror();
	}
	drain(u);
	fmt = u->fmt;
	switch(s){
	case 'b':	fmt.baud = v; break;
	case 'l':	fmt.bits = v; break;
	case 's':	fmt.stop = v; break;
	case 'p':	fmt.parity = f[0][1]; break;
	}
	if(u->console){
		s = conslock();
		r = u->set(u, &fmt);
		consunlock(s);
	}else{
		ilock(&u->l);
		r = u->set(u, &fmt);
		iunlock(&u->l);
	}
	if(r < 0)
		errorf("the line can't do %s", f[0]);
	u->fmt = fmt;
	poperror();
	qunlock(&u->wl);
}

static long
uartwrite(Chan *c, void *buf, long n, vlong off)
{
	char tmp[Chunk];
	Uart *u;
	int kind;

	USED(off);
	u = uartof(c);
	kind = c->qid.path & 0xf;
	switch(kind){
	case Qdata:
	case Qcons:
		for(long k = 0, w; k < n; k += w){
			w = n - k < Chunk ? n - k : Chunk;
			memmove(tmp, (char*)buf + k, w);
			if(kind == Qcons)
				termput(u, tmp, w, 0);
			else
				put(u, tmp, w, 0);
		}
		return n;
	case Qconsctl:
		ctlwrite(c, buf, n, ttyctl, u->tty);
		return n;
	case Qctl:
		ctlwrite(c, buf, n, uartctl, u);
		return n;
	}
	error(Eperm);
}

/* the machine's end: what's been written is given a moment to go */
static void
uartshutdown(void)
{
	/* looked at, not slept on: a writer may be asleep on orz still */
	for(int i = 0; i < nuart; i++)
		for(int ms = 0; ms < Endms && !drained(uarts[i]); ms += 10)
			waitms(10);
}

Dev uartdevtab = {
	.dc = 't',
	.name = "uart",
	.shutdown = uartshutdown,
	.attach = uartattach,
	.walk = uartwalk,
	.stat = uartstat,
	.open = uartopen,
	.create = devcreate,
	.close = uartclose,
	.read = uartread,
	.write = uartwrite,
	.remove = uartremove,
	.wstat = devwstat,
};
