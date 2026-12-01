#include "u.h"
#include "desc.h"

/*
 * USB descriptors taken apart (desc.h). A configuration comes whole: its
 * own descriptor, then each interface's, each followed by its endpoints'
 * and whatever its class adds, all of them a length, a type, and the rest.
 */

static int
get2(const unsigned char *p)
{
	return p[0] | p[1]<<8;
}

int
usbdesclen(const unsigned char *p, const unsigned char *e)
{
	if(e - p < 2 || p[0] < 2 || p[0] > e - p)
		return 0;
	return p[0];
}

int
usbfindconf(const unsigned char *d, int n, int value, const unsigned char **conf)
{
	const unsigned char *e;
	int len;

	for(e = d + n; e - d >= Dconflen; d += len){
		if(usbdesclen(d, e) < Dconflen || d[1] != Dconfig)
			return -1;
		len = get2(d+2);
		if(len < Dconflen || len > e - d)
			return -1;
		if(value < 0 || d[5] == value){
			*conf = d;
			return len;
		}
	}
	return -1;
}

int
usbiface(const unsigned char *conf, int n, int i, Uifdesc *f)
{
	const unsigned char *p, *e;
	int len;

	e = conf + n;
	for(p = conf; (len = usbdesclen(p, e)) != 0; p += len)
		if(p[1] == Dinterface && len >= Diflen && i-- == 0)
			break;
	if(len == 0)
		return -1;
	f->no = p[2];
	f->alt = p[3];
	f->class = p[5];
	f->sub = p[6];
	f->proto = p[7];
	f->str = p[8];
	f->p = p;
	for(p += len; (len = usbdesclen(p, e)) != 0; p += len)
		if(p[1] == Dinterface)
			break;
	f->e = p;
	return 0;
}

int
usbendpt(Uifdesc *f, int i, Uepdesc *ep)
{
	const unsigned char *p;
	int len, n;

	for(p = f->p; (len = usbdesclen(p, f->e)) != 0; p += len)
		if(p[1] == Dendpoint && len >= Deplen && (p[2] & 15) != 0 && (get2(p+4) & 0x7ff) != 0 && i-- == 0)
			break;
	if(len == 0)
		return -1;
	ep->addr = p[2] & 15;
	ep->in = p[2]>>7;
	ep->type = p[3] & 3;
	ep->mps = get2(p+4) & 0x7ff;
	ep->mult = p[5]>>3 & 3;
	ep->interval = p[6];
	ep->burst = 0;
	ep->esit = 0;
	/* a SuperSpeed endpoint's companion comes next (USB 3.2, 9.6.7) */
	p += len;
	n = usbdesclen(p, f->e);
	if(n >= 6 && p[1] == Dsscompanion){
		ep->burst = p[2] & 15;
		ep->esit = get2(p+4);
	}
	return 0;
}
