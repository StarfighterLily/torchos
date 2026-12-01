#include <u.h>
#include <libc.h>
#include <usb.h>

/*
 * usb/ether: the driver of a USB network adapter (usb(4)), run by usb/start:
 * one of the standard's kinds, ECM (Class Definitions for Communications
 * Devices 1.2, and its Ethernet Control Model subclass) or NCM. It's the
 * interface etherU0 of #l, or the first number that's free, until it's
 * unplugged.
 *
 *	usb/ether device interface
 *
 * The interface is the one for control; the one for data is the one its
 * union descriptor names, in whichever setting has endpoints. A process
 * moves frames each way, and one listens to what the adapter has to say of
 * its cable.
 *
 * When it's there, /lib/usbether is run with its name, /net/etherU0, to see
 * to its address.
 */

enum {
	Ecm	= 6,		/* the control interface's subclass */
	Ncm	= 13,

	/* class-specific descriptors' subtypes (CDC 1.2, table 13) */
	Union	= 0x06,
	Ethernet = 0x0f,

	Setfilter = 0x43,	/* ECM 1.2, 6.2.4 */
	Directed = 1<<2,
	Broadcast = 1<<3,
	Multicast = 1<<4,
	Allmulti = 1<<1,

	/* NCM 1.0, 6.2 */
	Getparams = 0x80,
	Setinsize = 0x86,

	Connection = 0x00,	/* notifications (CDC 1.2, table 20; PSTN 1.2, 6.5) */
	Speed	= 0x2a,

	Maxframe = 1514 + 4,
	Bufsize	= 16*1024,
};

static Usb *d;
static int ncm;
static Uepdesc ein, eout, enote;
static int fin, fout, fnote;
static int nic;
static int divisor, rem;
static u32 outmax;
static char ifname[32];
static int procs[3], nproc;	/* its processes */

/* the control interface's class-specific descriptor of that subtype, or nil */
static const uchar*
special(Uifdesc *f, int sub, int min)
{
	const uchar *p;
	int len;

	for(p = f->p; (len = usbdesclen(p, f->e)) != 0; p += len)
		if(p[1] == Dcsinterface && len >= min && p[2] == sub)
			return p;
	return nil;
}

static void
died(void)
{
	char err[ERRMAX];
	int pid;

	/* the others are in the group; so is this, which is to end with the reason */
	snprint(err, sizeof err, "%r");
	for(int i = 0; i < nproc; i++)
		if((pid = procs[i]) != getpid())
			postnote(PNPROC, pid, "kill");
	werrstr("%s", err);
	usbdied();
}

static void
frame(void *a, const uchar *p, int n)
{
	USED(a);
	if(n >= 14 && n <= Maxframe)
		write(nic, (void*)p, n);
}

static void
receive(void)
{
	static uchar buf[Bufsize];
	long n;

	while((n = read(fin, buf, sizeof buf)) >= 0)
		if(ncm)
			ncmunpack(buf, n, frame, nil);
		else
			frame(nil, buf, n);
	died();
}

static void
transmit(void)
{
	static uchar buf[Maxframe], block[Maxframe + Ncmhdr];
	uchar *p;
	long n;
	int seq;

	for(seq = 0; (n = read(nic, buf, sizeof buf)) > 0; seq++){
		p = buf;
		if(ncm){
			n = ncmpack(block, seq, buf, n, divisor, rem);
			p = block;
		}
		if(write(fout, p, n) != n)
			died();
		/* a short packet ends it: one of nothing, if the last was full */
		if(n % eout.mps == 0 && (u32)n != outmax && write(fout, p, 0) < 0)
			died();
	}
	died();
}

static void
link(int up)
{
	char buf[64];
	int fd;

	snprint(buf, sizeof buf, "%s/ctl", ifname);
	if((fd = open(buf, OWRITE)) < 0)
		return;
	fprint(fd, "link %s", up ? "up" : "down");
	close(fd);
}

static void
notifications(void)
{
	uchar buf[1024];
	long n;

	while((n = read(fnote, buf, sizeof buf)) >= 0)
		if(n >= 8 && buf[0] == (Rd2h|Rclass|Riface) && buf[1] == Connection)
			link(buf[2]);
	died();
}

/* the setting of the data interface with a bulk endpoint each way: -1 if there's none */
static int
datasetting(int no)
{
	Uifdesc f;
	int i;

	for(i = 0; usbiface(d->conf, d->nconf, i, &f) == 0; i++)
		if(f.no == no && usbfindep(&f, Epbulk, 1, &ein) == 0 && usbfindep(&f, Epbulk, 0, &eout) == 0)
			return f.alt;
	return -1;
}

/* NCM 1.0, 6.2.1: how a block to it is to be made. Blocks from it are to be no bigger than is read */
static int
ncmsetup(int ifno)
{
	uchar b[32], s[4];

	if(usbget(d, Rclass|Riface, Getparams, 0, ifno, b, 28) < 28)
		return -1;
	outmax = b[16] | b[17]<<8 | b[18]<<16 | (u32)b[19]<<24;
	divisor = b[20] | b[21]<<8;
	rem = b[22] | b[23]<<8;
	if(divisor > Ncmalign || outmax < Maxframe + Ncmhdr){
		werrstr("odd parameters");
		return -1;
	}
	if((b[4] | b[5]<<8 | b[6]<<16 | (u32)b[7]<<24) > Bufsize){
		s[0] = (uchar)Bufsize;
		s[1] = Bufsize>>8;
		s[2] = Bufsize>>16;
		s[3] = 0;
		if(usbput(d, Rclass|Riface, Setinsize, 0, ifno, s, 4) < 0)
			return -1;
	}
	return 0;
}

static void
start(void (*fn)(void))
{
	int pid;

	if((pid = rfork(RFPROC|RFMEM|RFNOWAIT)) == 0){
		fn();
		exits(nil);
	}
	if(pid < 0)
		usbdied();
	procs[nproc++] = pid;
}

/* the adapter's address, which is one of its strings, lower case */
static int
address(int str, char *ea)
{
	char buf[64];
	int i;

	usbstring(d, str, buf, sizeof buf);
	for(i = 0; i < 12; i++){
		ea[i] = buf[i] >= 'A' && buf[i] <= 'F' ? buf[i] - 'A' + 'a' : buf[i];
		if(!(ea[i] >= '0' && ea[i] <= '9') && !(ea[i] >= 'a' && ea[i] <= 'f'))
			return -1;
	}
	ea[12] = 0;
	return 0;
}

void
main(int argc, char *argv[])
{
	char ea[16], product[64], *p;
	char *hook[] = {"/bin/rc", "/lib/usbether", ifname, nil};
	const uchar *u, *en;
	Uifdesc f;
	int ifno, data, alt, i;
	Dir dir;

	ARGBEGIN{
	default:
		argc = 0;
	}ARGEND
	if(argc != 2){
		fprint(2, "usage: usb/ether device interface\n");
		exits("usage");
	}
	ifno = atoi(argv[1]);
	if((d = usbopen(argv[0])) == nil)
		usbdied();
	if(usbif(d, ifno, -1, &f) < 0 || f.class != Ccomm || (f.sub != Ecm && f.sub != Ncm))
		sysfatal("not a network adapter");
	ncm = f.sub == Ncm;
	if((u = special(&f, Union, 5)) == nil || (en = special(&f, Ethernet, 13)) == nil)
		sysfatal("its descriptors say too little");
	data = u[4];
	if(address(en[3], ea) < 0)
		sysfatal("it has no address");
	if((alt = datasetting(data)) < 0)
		sysfatal("no endpoints for data");
	/* setting 0, if it has no endpoints, is where an adapter waits: gone through, it begins afresh */
	if(alt != 0 && usbctl(d, "alt %d 0", data) < 0)
		usbdied();
	if(ncm && ncmsetup(ifno) < 0)
		usbdied();
	if(usbctl(d, "alt %d %d", data, alt) < 0)
		usbdied();
	usbput(d, Rclass|Riface, Setfilter, Directed|Broadcast|Multicast|Allmulti, ifno, nil, 0);	/* some know of no filter */
	if((fin = usbepopen(d, &ein)) < 0 || (fout = usbepopen(d, &eout)) < 0)
		usbdied();
	fnote = -1;
	if(usbfindep(&f, Epintr, 1, &enote) == 0)
		fnote = usbepopen(d, &enote);

	usbstring(d, d->product, product, sizeof product);
	for(p = product; *p != 0; p++)
		if(*p == '\'')
			*p = ' ';
	if((nic = open("/net/nic", ORDWR)) < 0)
		sysfatal("/net/nic: %r");
	for(i = 0; ; i++){
		snprint(ifname, sizeof ifname, "/net/etherU%d", i);
		if(fprint(nic, "etherU%d %s 0 '%s'", i, ea, product) > 0)
			break;
		if(i == 8)
			usbdied();
	}
	link(1);		/* until it says otherwise */
	if(dirstat(hook[1], &dir) == 0)
		switch(rfork(RFPROC|RFFDG|RFNOTEG|RFNOWAIT)){
		case -1:
			fprint(2, "usb/ether: %r\n");
			break;
		case 0:
			close(nic);
			close(fin);
			close(fout);
			exec(hook[0], hook);
			sysfatal("%s: %r", hook[0]);
		}
	procs[nproc++] = getpid();
	start(transmit);
	if(fnote >= 0)
		start(notifications);
	receive();
}
