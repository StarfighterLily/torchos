#include <u.h>
#include <libc.h>
#include "usb.h"

/*
 * A USB device by way of its files (usb(3)): its descriptors, control
 * transfers, and its endpoints' files.
 */

static char*
name(Usb *d, char *file, char *buf, int n)
{
	snprint(buf, n, "%s/%s", d->dir, file);
	return buf;
}

Usb*
usbopen(char *no)
{
	uchar desc[Ddevlen];
	char buf[64], *p;
	Usb *d;
	int fd;

	if((p = strrchr(no, '/')) != nil)
		no = p+1;
	if((d = mallocz(sizeof *d, 1)) == nil)
		return nil;
	snprint(d->no, sizeof d->no, "%s", no);
	snprint(d->dir, sizeof d->dir, "/dev/usb/%s", d->no);
	d->ep0 = -1;
	if((fd = open(name(d, "desc", buf, sizeof buf), OREAD)) < 0){
		free(d);
		return nil;
	}
	/* more than its configurations can be */
	if((d->confs = malloc(8*4096)) == nil || read(fd, desc, sizeof desc) != sizeof desc ||
	   (d->nconfs = read(fd, d->confs, 8*4096)) < 0){
		close(fd);
		usbclose(d);
		werrstr("no descriptors");
		return nil;
	}
	close(fd);
	d->class = desc[4];
	d->sub = desc[5];
	d->proto = desc[6];
	d->vid = desc[8] | desc[9]<<8;
	d->did = desc[10] | desc[11]<<8;
	d->mfr = desc[14];
	d->product = desc[15];
	d->serial = desc[16];
	if((fd = open(name(d, "ctl", buf, sizeof buf), OREAD)) >= 0){
		char ctl[512], *q;
		int n;

		n = read(fd, ctl, sizeof ctl - 1);
		close(fd);
		ctl[n < 0 ? 0 : n] = 0;
		if((q = strstr(ctl, "\nconfig ")) != nil)
			d->value = atoi(q + 8);
	}
	usbpick(d, d->value != 0 ? d->value : -1);
	if((d->ep0 = open(name(d, "ep0", buf, sizeof buf), ORDWR)) < 0){
		usbclose(d);
		return nil;
	}
	return d;
}

void
usbclose(Usb *d)
{
	if(d->ep0 >= 0)
		close(d->ep0);
	free(d->confs);
	free(d);
}

int
usbpick(Usb *d, int value)
{
	d->nconf = usbfindconf(d->confs, d->nconfs, value, &d->conf);
	if(d->nconf < 0){
		d->nconf = 0;
		d->conf = d->confs;
		return -1;
	}
	return 0;
}

int
usbctl(Usb *d, char *fmt, ...)
{
	char buf[64], cmd[128];
	va_list arg;
	int fd, n, r;

	va_start(arg, fmt);
	n = vsnprint(cmd, sizeof cmd, fmt, arg);
	va_end(arg);
	if((fd = open(name(d, "ctl", buf, sizeof buf), OWRITE)) < 0)
		return -1;
	r = write(fd, cmd, n) == n ? 0 : -1;
	close(fd);
	return r;
}

int
usbif(Usb *d, int no, int alt, Uifdesc *f)
{
	for(int i = 0; usbiface(d->conf, d->nconf, i, f) == 0; i++)
		if(f->no == no && (alt < 0 || f->alt == alt))
			return 0;
	werrstr("no such interface");
	return -1;
}

int
usbfindep(Uifdesc *f, int type, int in, Uepdesc *e)
{
	for(int i = 0; usbendpt(f, i, e) == 0; i++)
		if(e->type == type && e->in == in)
			return 0;
	werrstr("no such endpoint");
	return -1;
}

int
usbepopen(Usb *d, Uepdesc *e)
{
	char buf[64];

	snprint(buf, sizeof buf, "%s/ep%d%s", d->dir, e->addr, e->in ? "in" : "out");
	return open(buf, e->in ? OREAD : OWRITE);
}

static void
setup(uchar *s, int type, int req, int value, int index, int n)
{
	s[0] = type;
	s[1] = req;
	s[2] = value;
	s[3] = value>>8;
	s[4] = index;
	s[5] = index>>8;
	s[6] = n;
	s[7] = n>>8;
}

long
usbget(Usb *d, int type, int req, int value, int index, void *buf, int n)
{
	uchar s[8];

	setup(s, Rd2h|type, req, value, index, n);
	if(write(d->ep0, s, sizeof s) != sizeof s)
		return -1;
	return read(d->ep0, buf, n);
}

int
usbput(Usb *d, int type, int req, int value, int index, void *buf, int n)
{
	uchar s[8 + 64];

	if(n > (int)sizeof s - 8){
		werrstr("too much for a control transfer");
		return -1;
	}
	setup(s, Rh2d|type, req, value, index, n);
	memmove(s + 8, buf, n);
	return write(d->ep0, s, 8 + n) == 8 + n ? 0 : -1;
}

int
usbunhalt(Usb *d, Uepdesc *e)
{
	return usbput(d, Rstd|Rep, Rclearfeature, 0, e->addr | e->in<<7, nil, 0);
}

/* in the first language the device has (USB 2.0, 9.6.7): UTF-16, whose surrogates nothing here makes sense of */
char*
usbstring(Usb *d, int i, char *buf, int n)
{
	uchar s[256], lang[256];
	Rune r;
	long len;
	int k;

	buf[0] = 0;
	if(i == 0 || usbget(d, Rstd|Rdev, Rgetdesc, Dstring<<8, 0, lang, sizeof lang - 1) < 4)
		return buf;
	len = usbget(d, Rstd|Rdev, Rgetdesc, Dstring<<8 | i, lang[2] | lang[3]<<8, s, sizeof s - 1);
	if(len < 2 || s[1] != Dstring)
		return buf;
	if(len > s[0])
		len = s[0];
	for(k = 0, i = 2; i+1 < len && k < n - UTFmax; i += 2){
		r = s[i] | s[i+1]<<8;
		if(r < ' ' || r == 0x7f || (r >= 0xd800 && r < 0xe000))
			r = ' ';
		k += runetochar(buf + k, &r);
	}
	while(k > 0 && buf[k-1] == ' ')
		k--;
	buf[k] = 0;
	return buf;
}

int
usbwait(char *no)
{
	char buf[64];

	snprint(buf, sizeof buf, "/dev/usb/%s/wait", no);
	return open(buf, OREAD);
}

noreturn void
usbdied(void)
{
	char err[ERRMAX];

	snprint(err, sizeof err, "%r");
	if(strcmp(err, "i/o on hungup channel") != 0 && strcmp(err, "file does not exist") != 0)
		fprint(2, "%s: %s\n", argv0, err);
	exits(err);
}

/* the interface's report descriptor, as long as its HID descriptor says: how long */
int
hidreportdesc(Usb *d, Uifdesc *f, uchar *buf, int max)
{
	const uchar *p;
	int len, n;

	for(p = f->p; (len = usbdesclen(p, f->e)) != 0; p += len)
		if(p[1] == Dhid && len >= 9 && p[6] == Dreport){
			n = p[7] | p[8]<<8;
			return usbget(d, Rstd|Riface, Rgetdesc, Dreport<<8, f->no, buf, n < max ? n : max);
		}
	werrstr("no report descriptor");
	return -1;
}
