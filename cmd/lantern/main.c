#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <9p.h>
#include <gfx.h>
#include "dat.h"

/*
 * lantern [-f font] [-s scale] [-i script] [command...]: the window
 * system (lantern(1)). With a command, the first window runs rc -c with
 * it; without, the script is run, or /adm/lantern if there's anything in
 * it, or else /lib/lantern/start (the bar and a shell). It ends when its last window
 * that isn't docked does, and the console has the screen, the keyboard
 * and the mouse back.
 */

enum {
	Framems	= 16,		/* no more often than this is the screen painted */
	Densew	= 2400,		/* a screen wider is drawn at twice the size */
	Cmdmax	= 4096,
};

Font *font, *uifont, *titlefont;
int Border = 4, Title = 22, Corner = 18, Scroll = 12, Pad = 4, scale = 1;
Image *scr;
int quitting;
uvlong npaint, nspaint;

static long paintsem;
static long painting;		/* the painter has been woken and hasn't got there yet */
static int tospawn, fromspawn;	/* the spawner's pipes */
static int kids[8], nkid;
static char *deadend;

void
wakepaint(void)
{
	if(cas(&painting, 0, 1))
		semrelease(&paintsem, 1);
}

static void
usage(void)
{
	fprint(2, "usage: lantern [-f font] [-s 1|2] [-i script] [command...]\n");
	exits("usage");
}

/*
 * The spawner.
 */
static void
startcmd(int id, char *cmd)
{
	char spec[16], *shell[] = {"/bin/rc", "-i", nil}, *run[] = {"/bin/rc", "-c", cmd, nil}, *script[] = {"/bin/rc", cmd, nil};
	int fd;

	if(id == 0){
		/* the start-up script: on the console, with /n/lantern as Lantern has it */
		for(fd = 3; fd < 64; fd++)
			close(fd);
		notify(nil);
		exec(script[0], script);
		fprint(2, "lantern: /bin/rc: %r\n");
		exits("exec");
	}
	snprint(spec, sizeof spec, "%d", id);
	if((fd = open("/srv/lantern", ORDWR)) < 0){
		fprint(2, "lantern: /srv/lantern: %r\n");
		exits("srv");
	}
	if(mount(fd, -1, "/dev", MBEFORE, spec) < 0)
		exits("mount");		/* the window went first */
	for(fd = 0; fd < 64; fd++)
		close(fd);
	if(open("/dev/cons", ORDWR) != 0)
		exits("cons");
	dup(0, 1);
	dup(0, 2);
	notify(nil);
	if(cmd[0] != 0)
		exec(run[0], run);
	else
		exec(shell[0], shell);
	fprint(2, "lantern: /bin/rc: %r\n");
	exits("exec");
}

static void
ignore(void *u, char *msg)
{
	USED(u);
	noted(strcmp(msg, "interrupt") == 0 || strcmp(msg, "hangup") == 0 ? NCONT : NDFLT);
}

/* requests are "id command" and a 0; the answer a pid */
static void
spawner(int in, int out)
{
	char buf[Cmdmax], *p;
	long n;
	int pid;

	notify(ignore);
	while((n = read(in, buf, sizeof buf - 1)) > 0){
		buf[n] = 0;
		if((p = strchr(buf, ' ')) == nil)
			continue;
		*p++ = 0;
		pid = rfork(RFPROC|RFFDG|RFNAMEG|RFENVG|RFNOTEG|RFNOWAIT);
		if(pid == 0)
			startcmd(atoi(buf), p);
		fprint(out, "%d", pid);
	}
	exits(nil);
}

int
spawn(int id, char *cmd)
{
	char buf[Cmdmax];
	long n;

	if(cmd == nil)
		cmd = "";
	n = snprint(buf, sizeof buf, "%d %s", id, cmd);
	if(write(tospawn, buf, n) != n || (n = read(fromspawn, buf, sizeof buf - 1)) <= 0)
		return -1;
	buf[n] = 0;
	return atoi(buf);
}

static void
startspawner(void)
{
	int a[2], b[2];

	if(pipe(a) < 0 || pipe(b) < 0)
		sysfatal("pipe: %r");
	switch(rfork(RFPROC|RFFDG|RFNOTEG|RFNOWAIT)){
	case -1:
		sysfatal("rfork: %r");
	case 0:
		close(a[0]);
		close(b[0]);
		spawner(a[1], b[1]);
	}
	close(a[1]);
	close(b[1]);
	tospawn = a[0];
	fromspawn = b[0];
}

/*
 * The painter: the graphical windows' new pixels attached, what's dirty
 * drawn, what's damaged composed. Only here are segments attached and let go.
 */
static void
attach(Window *w)
{
	Image *m;
	char *va;

	w->newseg = 0;
	if(!w->graphic){
		imgfree(w->img);
		w->img = imgalloc(w->w, w->h);
		if(w->segva != nil)
			segdetach(w->segva);
		w->segva = nil;
		free(w->t.shown);
		w->t.shown = nil;
		if(!w->hidden)
			damage(w->r);
		return;
	}
	if(w->seg[0] == 0)
		return;
	if((va = segattach(0, w->seg, nil, 0)) == nil){
		fprint(2, "lantern: %s: %r\n", w->seg);
		return;
	}
	if((m = imgof((u32*)va, w->w, w->h, w->w)) == nil){
		segdetach(va);
		return;
	}
	imgfree(w->img);
	if(w->segva != nil)
		segdetach(w->segva);
	w->img = m;
	w->segva = va;
	if(!w->hidden)
		damage(w->r);
}

Window *dead;

static void
bury(void)
{
	Window *w;

	while((w = dead) != nil){
		dead = w->nextdead;
		imgfree(w->img);
		if(w->segva != nil)
			segdetach(w->segva);
		free(w);
	}
}

/* 1 if there was anything to */
static int
paint(void)
{
	bury();
	for(int i = 0; i < nstack; i++){
		if(stack[i]->newseg)
			attach(stack[i]);
		if(stack[i]->t.dirty && !stack[i]->hidden)
			textdraw(stack[i]);
	}
	return compose();
}

static void
painter(void)
{
	vlong last, t;

	last = 0;
	while(!quitting){
		while(semacquire(&paintsem, 1) < 0)
			;
		t = (nsec() - last) / 1000000;
		if(t < Framems - 10)	/* a sleep is a tick at least */
			sleep(1);
		srvlock(&fs);
		last = nsec();
		npaint += paint();
		painting = 0;		/* after: what it damages itself it has painted */
		t = nsec();
		nspaint += t - last;
		srvunlock(&fs);
		last = t;
	}
}

static void
kid(void (*f)(void))
{
	int pid;

	switch(pid = rfork(RFPROC|RFMEM|RFNOWAIT|RFNOTEG)){
	case -1:
		sysfatal("rfork: %r");
	case 0:
		notify(nil);
		f();
		exits(nil);
	}
	kids[nkid++] = pid;
}

static void
server(void)
{
	srv(&fs);
}

static void
post(void)
{
	int p[2], fd;

	if(pipe(p) < 0)
		sysfatal("pipe: %r");
	fs.infd = fs.outfd = p[1];
	/* one left by a Lantern that was killed: ours is the one that has the screen */
	remove("/srv/lantern");
	if((fd = create("/srv/lantern", OWRITE|OEXCL, 0600)) < 0)
		sysfatal("/srv/lantern: %r");
	if(fprint(fd, "%d", p[0]) < 0){
		remove("/srv/lantern");
		sysfatal("/srv/lantern: %r");
	}
	close(fd);
	kid(server);
	if(mount(p[0], -1, "/n/lantern", MREPL, "") < 0)
		deadend = "can't mount /n/lantern";
	close(p[0]);
}

/* what's run when there's no command: nil if there's nothing, and a shell's window is made */
static char*
startup(void)
{
	static char *scripts[] = {"/adm/lantern", "/lib/lantern/start"};
	Dir d;

	for(int i = 0; i < (int)nelem(scripts); i++)
		if(dirstat(scripts[i], &d) == 0 && d.length > 0)
			return scripts[i];
	return nil;
}

/* everything drawn n times as large: the screen's pixels are smaller (graphics.md, "Density") */
static void
setscale(int n)
{
	scale = n;
	Border *= n;
	Title *= n;
	Corner *= n;
	Scroll *= n;
	Pad *= n;
}

void
main(int argc, char **argv)
{
	char cmd[Cmdmax], *p, *fontname, *script;
	int i, s;

	fontname = nil;
	script = nil;
	s = 0;
	ARGBEGIN{
	case 'i':
		script = EARGF(usage());
		break;
	case 'f':
		fontname = EARGF(usage());
		break;
	case 's':
		s = atoi(EARGF(usage()));
		if(s != 1 && s != 2)
			usage();
		break;
	default:
		usage();
	}ARGEND
	p = cmd;
	cmd[0] = 0;
	for(i = 0; i < argc; i++)
		p = strecpy(strecpy(p, cmd + sizeof cmd, i > 0 ? " " : ""), cmd + sizeof cmd, argv[i]);
	fsinit();
	startspawner();
	drawinit();
	setscale(s != 0 ? s : scr->w > Densew ? 2 : 1);
	if(fontname == nil && scale > 1)
		fontname = "/lib/font/spleen/16x32.font";
	if((font = fontopen(fontname)) == nil)
		sysfatal("the font: %r");
	if((uifont = fontopen("/lib/font/sans/14.font")) == nil)
		uifont = font;
	if((titlefont = fontopen("/lib/font/sans/14b.font")) == nil)
		titlefont = uifont;
	mousex = scr->w / 2;
	mousey = scr->h / 2;
	movecursor(mousex, mousey);
	notify(ignore);
	post();
	if(cmd[0] != 0)
		script = nil;
	else if(script == nil)
		script = startup();
	if(deadend == nil){
		srvlock(&fs);
		if(script != nil){
			if(spawn(0, script) <= 0)
				deadend = "can't start a process";
		}else if(winnew(rect(0, 0, 0, 0), cmd, 0) == nil)
			deadend = "can't make a window";
		srvunlock(&fs);
	}
	if(deadend == nil){
		kid(kbdproc);
		kid(mouseproc);
		painter();
	}
	/*
	 * No windows are left, and whatever is still open in them comes to its
	 * end as the server goes. The lock isn't taken: who has it may be one
	 * that's killed, and from here on there's nobody to keep it from.
	 */
	remove("/srv/lantern");
	for(i = 0; i < nkid; i++)
		postnote(PNPROC, kids[i], "kill");
	close(fs.infd);		/* the server's end, which this process has too: or the unmount would wait for it */
	unmount(nil, "/n/lantern");
	if(deadend != nil)
		sysfatal("%s: %r", deadend);
	exits(nil);
}
