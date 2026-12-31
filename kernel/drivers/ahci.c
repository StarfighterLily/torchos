#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * AHCI (Serial ATA AHCI 1.3.1, Intel): SATA disks, sdC0, sdC1... in #S,
 * numbered by port, so the disk on port 2 is sdC2. VirtualBox's disks and
 * most laptops' from 2008 to 2018; QEMU's q35 has one too, with the boot
 * disk on port 0.
 *
 * One command at a time a port, in slot 0 (#S's lock sees to that), with
 * one PRD: the buffer #S gives is physically contiguous. A port's command
 * list, received FISes and command table share a page. The interrupt is
 * MSI where the controller has it, otherwise (or with ahci=poll) the
 * waiter polls every millisecond. ATA commands are ATA8-ACS's. After any
 * error (but SMART refused: portrestart) the disk is reset, so nothing it was still doing can land in the
 * next command's buffer.
 *
 * A disk's write cache may hold a write that's been answered, until a
 * FLUSH CACHE after it is. IDENTIFY and SMART's data and verdict are the
 * only other things a disk is asked (#S's identify and smart). Owed: hot
 * plug; ATAPI drives.
 */

enum {
	/* the HBA's registers (3.1) */
	Cap	= 0x00,
	Ghc	= 0x04,
	Is	= 0x08,
	Pi	= 0x0c,
	Cap2	= 0x24,
	Bohc	= 0x28,

	Caps64a	= 1<<31,	/* 64-bit addresses */
	Capsss	= 1<<27,	/* staggered spin-up: a port's device waits for PxCMD.SUD */
	Ghcae	= 1<<31,	/* AHCI enable */
	Ghcie	= 1<<1,		/* interrupt enable */
	Cap2boh	= 1<<0,		/* BIOS/OS handoff */
	Bohcbos	= 1<<0,		/* BIOS owned */
	Bohcoos	= 1<<1,		/* OS owned */
	Bohcbb	= 1<<4,		/* BIOS busy */

	/* a port's (3.3), at 0x100 + 0x80*port */
	Pclb	= 0x00,
	Pclbu	= 0x04,
	Pfb	= 0x08,
	Pfbu	= 0x0c,
	Pis	= 0x10,
	Pie	= 0x14,
	Pcmd	= 0x18,
	Ptfd	= 0x20,
	Psig	= 0x24,
	Pssts	= 0x28,
	Psctl	= 0x2c,
	Pserr	= 0x30,
	Pci	= 0x38,

	Cmdst	= 1<<0,		/* start: process the command list */
	Cmdsud	= 1<<1,		/* spin up device */
	Cmdfre	= 1<<4,		/* FIS receive enable */
	Cmdfr	= 1<<14,	/* FIS receive running */
	Cmdcr	= 1<<15,	/* command list running */

	Tfderr	= 1<<0,		/* the task file's status: ATA's ERR, DRQ, DF, BSY */
	Tfddrq	= 1<<3,
	Tfddf	= 1<<5,
	Tfdbsy	= 1<<7,
	Tfdabrt	= 1<<10,	/* its error's ABRT: the disk doesn't do that command */

	Detmask	= 0xf,		/* PxSSTS.DET, and PxSCTL.DET */
	Detok	= 3,		/* a device, and communication with it */
	Detpresent = 1,		/* a device, no communication yet; in PxSCTL, COMRESET */
	Sigata	= 0x00000101,	/* PxSIG of a disk; ATAPI is 0xeb140101 */

	/* PxIS: what's done, and the errors that stop the port (3.3.5); INFS doesn't */
	Isdhrs	= 1<<0,		/* a D2H register FIS: a DMA command finished */
	Ispss	= 1<<1,		/* a PIO setup FIS: IDENTIFY */
	Isdss	= 1<<2,
	Issdbs	= 1<<3,
	Isofs	= 1<<24,
	Isifs	= 1<<27,
	Ishbds	= 1<<28,
	Ishbfs	= 1<<29,
	Istfes	= 1<<30,
	Iserrs	= Isofs|Isifs|Ishbds|Ishbfs|Istfes,

	/* the page a port has: where each part of it is, with the alignment 4.2 asks */
	Mcl	= 0x000,	/* command list: 32 headers of 32 bytes, 1 KB aligned */
	Mfis	= 0x400,	/* received FISes: 256 bytes, 256 aligned */
	Mrfis	= Mfis+0x40,	/* the last D2H register FIS (4.2.1): the disk's registers as a command left them */
	Mct	= 0x500,	/* command table: the FIS, then at 0x80 the PRDs; 128 aligned */
	Mid	= 0x600,	/* IDENTIFY's 512 bytes, or SMART's */

	Chw	= 1<<6,		/* a command header's write bit: data to the device */
	Prdi	= 1u<<31,	/* interrupt when this PRD is done */

	/* ATA commands */
	Fish2d	= 0x27,		/* a host-to-device register FIS */
	Identify = 0xec,
	Readdma	= 0xc8,
	Writedma = 0xca,
	Readdmaext = 0x25,
	Writedmaext = 0x35,
	Flushcache = 0xe7,
	Flushcacheext = 0xea,
	/* SMART's (7.53), the feature register in the second byte, and the LBA that has to go with them */
	Smartdata = 0xb0 | 0xd0<<8,
	Smartlimits = 0xb0 | 0xd1<<8,	/* obsolete since ATA-5, and there all the same */
	Smartstatus = 0xb0 | 0xda<<8,
	Smartlba = 0xc24f00,

	Waitms	= 30*1000,	/* a command the disk hasn't answered by then never will be */
	Flushms	= 90*1000,	/* but a full cache to a slow disk may take longer (ATA8-ACS, FLUSH CACHE) */
	Identms	= 5*1000,	/* the same for IDENTIFY, at boot, where the wait holds up everything */
	Stopms	= 500,		/* PxCMD.CR and FR, after ST and FRE are cleared (10.1.2) */
	Readyms	= 5*1000,	/* a disk's BSY and DRQ to clear after a reset */
	Linkms	= 1000,		/* a device present to finish talking to the port */
	Spinupms = 20,		/* a device told to spin up to say it's there */
};

typedef struct Ctlr Ctlr;
typedef struct Port Port;

struct Port {
	SDunit	unit;
	Ctlr	*c;
	volatile u8 *r;		/* its registers */
	u8	*mem;		/* command list, FISes and table */
	uintptr	pa;		/* mem's physical address */
	int	lba48;
	int	flushcmd;
	int	failed;		/* a reset didn't bring the disk back */
	u32	is;		/* PxIS bits since the command was issued */
	Lock	isl;
	Rendez	rz;
};

struct Ctlr {
	Pcidev	*pci;
	volatile u8 *r;
	u32	cap;
	int	intr;		/* an MSI wakes waiters; otherwise they poll */
	int	failed;		/* a port wouldn't stop: no more bus mastering, nothing works */
	Port	*port[32];
};

static char Eahci[] = "ahci controller failed";
static char Efailed[] = "disk failed";
static char Etimeout[] = "disk not answering";
static char Erefused[] = "the disk refused";

static u32
r32(volatile u8 *r, int off)
{
	return *(volatile u32*)(r + off);
}

static void
w32(volatile u8 *r, int off, u32 v)
{
	*(volatile u32*)(r + off) = v;
}

static volatile u8*
portregs(Ctlr *c, int i)
{
	return c->r + 0x100 + 0x80*i;
}

static void
say(Ctlr *c, char *what, int port)
{
	u32 bdf;

	bdf = c->pci->bdf;
	print("torch: ahci %d.%d.%d port %d: %s\n", bdf >> 8, (bdf >> 3) & 31, bdf & 7, port, what);
}

static int
never(void *a)
{
	USED(a);
	return 0;
}

/*
 * A moment's wait between looks at a register: nothing at boot, before
 * there are processes (the caller spins); after, a millisecond's sleep,
 * so that a slow reset doesn't hold up the machine.
 */
static void
breathe(void)
{
	Rendez rz;

	if(up == nil)
		return;
	memset(&rz, 0, sizeof rz);
	tsleepkeep(&rz, never, nil, 1);
}

/* wait until (reg & mask) == want, at most ms; -1 if it never was */
static int
spinfor(volatile u8 *r, int reg, u32 mask, u32 want, int ms)
{
	u64 start;

	start = archns();
	while((r32(r, reg) & mask) != want){
		if(archns() - start > (u64)ms*1000000)
			return -1;
		breathe();
	}
	return 0;
}

static void
pause(int ms)
{
	u64 start;

	start = archns();
	while(archns() - start < (u64)ms*1000000)
		breathe();
}

/*
 * Stop the port processing its command list, and with fis set stop it
 * receiving FISes too; -1 if it won't (10.1.2, 10.3.2). Once CR is clear
 * the port no longer touches the command it had.
 */
static int
portstop(volatile u8 *r, int fis)
{
	u32 cmd;

	cmd = r32(r, Pcmd);
	if(cmd & (Cmdst|Cmdcr)){
		w32(r, Pcmd, cmd & ~Cmdst);
		if(spinfor(r, Pcmd, Cmdcr, 0, Stopms) < 0)
			return -1;
	}
	cmd = r32(r, Pcmd);
	if(fis && (cmd & (Cmdfre|Cmdfr))){
		w32(r, Pcmd, cmd & ~Cmdfre);
		if(spinfor(r, Pcmd, Cmdfr, 0, Stopms) < 0)
			return -1;
	}
	return 0;
}

/*
 * Give up on the controller: a port that won't stop may yet write into
 * the buffer it was given, so the controller loses bus mastering, and
 * with it every port. Their pages stay theirs.
 */
static void
ctlrfail(Ctlr *c)
{
	c->failed = 1;
	pcimaster(c->pci, 0);
}

/*
 * After an error, or a command that never finished: stop the port, which
 * abandons the command; reset the disk with a COMRESET (10.4.2), so that
 * whatever it was still doing ends there and can't come back as the next
 * command's data; wait for the link and the disk to be ready, clear the
 * errors, and start again (6.2.2.1). A port that won't stop fails the
 * controller; a disk that doesn't come back from its reset fails the port.
 */
static void
portrecover(Port *p)
{
	volatile u8 *r;
	u32 sctl;

	r = p->r;
	if(portstop(r, 0) < 0){
		ctlrfail(p->c);
		return;
	}
	sctl = r32(r, Psctl) & ~Detmask;
	w32(r, Psctl, sctl | Detpresent);
	pause(2);		/* COMRESET is held at least 1 ms */
	w32(r, Psctl, sctl);
	if(spinfor(r, Pssts, Detmask, Detok, Linkms) < 0){
		p->failed = 1;
		return;
	}
	w32(r, Pserr, ~0u);
	if(spinfor(r, Ptfd, Tfdbsy|Tfddrq, 0, Readyms) < 0){
		p->failed = 1;
		return;
	}
	w32(r, Pserr, ~0u);
	w32(r, Pis, ~0u);
	w32(r, Pcmd, r32(r, Pcmd) | Cmdst);
}

/*
 * After a command the disk refused, which ended it: the port stopped and
 * started, its errors cleared (6.2.2.1), and the disk left alone if it's
 * ready for another.
 */
static void
portrestart(Port *p)
{
	volatile u8 *r;

	r = p->r;
	if(portstop(r, 0) < 0){
		ctlrfail(p->c);
		return;
	}
	if(r32(r, Ptfd) & (Tfdbsy|Tfddrq)){
		portrecover(p);
		return;
	}
	w32(r, Pserr, ~0u);
	w32(r, Pis, ~0u);
	w32(r, Pcmd, r32(r, Pcmd) | Cmdst);
}

/* PxIS's bits since the last look, kept, and cleared in the port */
static u32
portis(Port *p)
{
	u32 is;

	ilock(&p->isl);		/* the interrupt may be on one CPU and the command on another */
	is = r32(p->r, Pis);
	if(is)
		w32(p->r, Pis, is);
	is = p->is |= is;
	iunlock(&p->isl);
	return is;
}

static int
portdone(void *a)
{
	Port *p;

	p = a;
	return (r32(p->r, Pci) & 1) == 0 || (portis(p) & Iserrs) != 0 || p->c->failed;
}

static void
ahciintr(Ureg *u, void *a)
{
	volatile u8 *r;
	Ctlr *c;
	u32 is;
	int i;

	USED(u);
	c = a;
	is = r32(c->r, Is);
	for(i = 0; i < 32; i++){
		if((is & 1u<<i) == 0)
			continue;
		if(c->port[i] != nil){
			portis(c->port[i]);
			wakeup(&c->port[i]->rz);
		}else{
			r = portregs(c, i);	/* not ours, but it would be raised again */
			w32(r, Pis, r32(r, Pis));
		}
	}
	w32(c->r, Is, is);	/* after the ports', or it's raised again (10.7.2.1) */
}

/*
 * Run ATA command cmd (its feature register in the second byte, for one
 * that has any) on the port's disk: nsec sectors at lba, len bytes
 * to or from physical address pa through one PRD (none if len is 0),
 * waiting at most ms.
 * Waited for by sleeping when there's a process, else by spinning
 * (IDENTIFY, at boot). nil, or the error the disk or the wait came to.
 */
static char*
command(Port *p, int cmd, uvlong lba, u32 nsec, uintptr pa, u32 len, int write, int ms)
{
	volatile u32 *h;
	u8 *f;
	u32 *prd;
	u64 start;
	u32 tfd;
	int ok;

	if(p->c->failed)
		return Eahci;
	if(p->failed)
		return Efailed;
	h = (u32*)(p->mem + Mcl);
	h[0] = 5 | (write ? Chw : 0) | (len > 0)<<16;	/* a FIS of 5 words; 1 PRD, or none */
	h[1] = 0;
	h[2] = p->pa + Mct;
	h[3] = (u64)(p->pa + Mct) >> 32;
	f = p->mem + Mct;
	memset(f, 0, 0x80);
	f[0] = Fish2d;
	f[1] = 0x80;		/* this is a command */
	f[2] = cmd;
	f[3] = cmd >> 8;
	f[4] = lba;
	f[5] = lba >> 8;
	f[6] = lba >> 16;
	f[7] = 1<<6;		/* LBA */
	if(cmd == Readdma || cmd == Writedma)
		f[7] |= (lba >> 24) & 0xf;
	else{
		f[8] = lba >> 24;
		f[9] = lba >> 32;
		f[10] = lba >> 40;
	}
	f[12] = nsec;
	f[13] = nsec >> 8;
	prd = (u32*)(f + 0x80);
	prd[0] = pa;		/* bit 0 is reserved: buffers are at least word aligned */
	prd[1] = (u64)pa >> 32;
	prd[2] = 0;
	prd[3] = (len > 0 ? len - 1 : 0) | Prdi;	/* an even count, less one */
	ilock(&p->isl);		/* what the interrupt found of the last command, it has put in by now */
	p->is = 0;
	iunlock(&p->isl);
	coherence();	/* the table before the port is told */
	w32(p->r, Pci, 1);

	start = archns();
	while(!portdone(p)){
		if(archns() - start > (u64)ms*1000000){
			print("torch: %s: command %#x at %llu not answered\n", p->unit.name, cmd, lba);
			portrecover(p);
			return Etimeout;
		}
		if(up != nil)
			tsleepkeep(&p->rz, portdone, p, p->c->intr ? 100 : 1);
	}
	coherence();	/* what the disk wrote, after it said it's done */
	if(p->c->failed)
		return Eahci;
	tfd = r32(p->r, Ptfd);
	ok = (p->is & Iserrs) == 0 && (tfd & (Tfderr|Tfddf)) == 0 && (r32(p->r, Pci) & 1) == 0;
	/* one of SMART's that this disk doesn't do, and nothing else wrong */
	if(!ok && cmd >> 8 != 0 && (p->is & Iserrs) == Istfes && (tfd & (Tfdabrt|Tfderr|Tfddf)) == (Tfdabrt|Tfderr)){
		portrestart(p);
		return Erefused;
	}
	if(!ok){
		print("torch: %s: command %#x at %llu failed: port %#x, task file %#x\n",
			p->unit.name, cmd, lba, p->is, tfd);
		portrecover(p);
		return Eio;
	}
	return nil;
}

static void
ahcibio(SDunit *u, int write, void *buf, u32 nsec, uvlong sec)
{
	Port *p;
	uintptr pa;
	char *e;
	int cmd;

	p = u->ctlr;
	pa = PADDR(buf);
	if((p->c->cap & Caps64a) == 0 && (u64)pa + nsec*u->secsize > 1ULL<<32)
		error("ahci: buffer above 4 GB");
	if(p->lba48)
		cmd = write ? Writedmaext : Readdmaext;
	else
		cmd = write ? Writedma : Readdma;
	if((e = command(p, cmd, sec, nsec, pa, nsec*u->secsize, write, Waitms)) != nil)
		error(e);
}

static void
ahciflush(SDunit *u)
{
	Port *p;
	char *e;

	p = u->ctlr;
	if((e = command(p, p->flushcmd, 0, 0, 0, 0, 0, Flushms)) != nil)
		error(e);
}

/* one that gives 512 bytes, put in b */
static char*
ask(Port *p, int cmd, uvlong lba, uchar *b)
{
	char *e;

	if((e = command(p, cmd, lba, 1, p->pa + Mid, 512, 0, Waitms)) == nil)
		memmove(b, p->mem + Mid, 512);
	return e;
}

static void
ahciidentify(SDunit *u, uchar *b)
{
	char *e;

	if((e = ask(u->ctlr, Identify, 0, b)) != nil)
		error(e);
}

/*
 * SMART READ DATA, READ THRESHOLDS (zeros, no limit, from a disk that
 * refuses it: it's obsolete), and what RETURN STATUS leaves in the LBA's middle
 * and high bytes: 4F C2 as they were if all's well, F4 2C if it isn't.
 */
static void
ahcismart(SDunit *u, uchar *b)
{
	Port *p;
	char *e;

	p = u->ctlr;
	ahciidentify(u, b);
	if((b[2*85] & 1) == 0)
		error("SMART is off");
	if((e = ask(p, Smartdata, Smartlba, b)) != nil)
		error(e);
	memset(b + 512, 0, 512);
	if((e = ask(p, Smartlimits, Smartlba, b + 512)) != nil && e != Erefused)
		error(e);
	if((e = command(p, Smartstatus, Smartlba, 0, 0, 0, 0, Waitms)) != nil)
		error(e);
	b[1024] = p->mem[Mrfis + 5];
	b[1025] = p->mem[Mrfis + 6];
}

/*
 * The IDENTIFY string of nw words at word w, into s, its trailing blanks
 * gone: each word holds two bytes, the first in its top byte.
 */
static void
idstring(u16 *id, int w, int nw, char *s, int n)
{
	int i, j;

	j = 0;
	for(i = 0; i < 2*nw && j < n-1; i++){
		s[j] = i & 1 ? id[w + i/2] : id[w + i/2] >> 8;
		if(s[j] < ' ' || s[j] > '~')
			s[j] = '?';
		j++;
	}
	while(j > 0 && s[j-1] == ' ')
		j--;
	s[j] = 0;
}

/*
 * What IDENTIFY DEVICE says (ATA8-ACS 7.16): the model, the sectors and
 * their size, LBA48 or not, a write cache in use or not (words 82 and 85,
 * bit 5) and what flushes it, SMART or not (word 82, bit 0). -1 if the
 * disk has no LBA.
 */
static int
identify(Port *p)
{
	u16 *id;
	u32 ss;

	id = (u16*)(p->mem + Mid);
	if(command(p, Identify, 0, 0, p->pa + Mid, 512, 0, Identms) != nil)
		return -1;
	if((id[49] & 1<<9) == 0)
		return -1;
	idstring(id, 27, 20, p->unit.model, sizeof p->unit.model);
	p->unit.sectors = id[60] | (u32)id[61] << 16;
	if((id[83] & 0xc000) == 0x4000 && (id[83] & 1<<10)){
		p->lba48 = 1;
		p->unit.sectors = id[100] | (u64)id[101] << 16 | (u64)id[102] << 32 | (u64)id[103] << 48;
	}
	if((id[83] & 0xc000) == 0x4000 && (id[82] & 1<<5) && (id[87] & 0xc000) == 0x4000 && (id[85] & 1<<5)){
		p->flushcmd = p->lba48 && (id[83] & 1<<13) ? Flushcacheext : Flushcache;
		p->unit.flush = ahciflush;
	}
	p->unit.identify = ahciidentify;
	if((id[83] & 0xc000) == 0x4000 && (id[82] & 1))
		p->unit.smart = ahcismart;
	p->unit.secsize = 512;
	if((id[106] & 0xc000) == 0x4000 && (id[106] & 1<<12)){
		ss = 2 * (id[117] | (u32)id[118] << 16);	/* given in words */
		p->unit.secsize = ss;	/* sdadd refuses what it can't use */
	}
	return 0;
}

/*
 * Port i, already idled, given its page and started, and its disk
 * identified and given to #S; nothing if there's no disk there, or what
 * there is isn't one (10.1.2). The page stays the port's if it fails
 * after the port has it and won't stop: the port may still use it.
 */
static void
portinit(Ctlr *c, int i, int unit)
{
	Page *pg;
	Port *p;
	volatile u8 *r;
	u32 det;

	r = portregs(c, i);
	if((c->cap & Capsss) && (r32(r, Pcmd) & Cmdsud) == 0){
		w32(r, Pcmd, r32(r, Pcmd) | Cmdsud);
		spinfor(r, Pssts, Detmask, Detpresent, Spinupms);
	}
	det = r32(r, Pssts) & Detmask;
	if(det == Detpresent)
		spinfor(r, Pssts, Detmask, Detok, Linkms);
	det = r32(r, Pssts) & Detmask;
	if(det != Detok){
		if(det != 0)
			say(c, "a device that won't talk", i);
		return;
	}
	p = malloc(sizeof *p);
	pg = pagealloc(0, Okernel);
	if(p == nil || pg == nil){
		say(c, "no memory", i);
		free(p);
		if(pg != nil)
			pagefree(pg);
		return;
	}
	p->c = c;
	p->r = r;
	p->pa = pagepa(pg);
	p->mem = pageva(pg);
	memset(p->mem, 0, PGSIZE);
	if((c->cap & Caps64a) == 0 && p->pa >= 1ULL<<32){
		say(c, "memory above 4 GB", i);
		pagefree(pg);
		free(p);
		return;
	}
	w32(r, Pclb, p->pa + Mcl);
	w32(r, Pclbu, (u64)(p->pa + Mcl) >> 32);
	w32(r, Pfb, p->pa + Mfis);
	w32(r, Pfbu, (u64)(p->pa + Mfis) >> 32);
	w32(r, Pcmd, r32(r, Pcmd) | Cmdfre);
	w32(r, Pserr, ~0u);
	w32(r, Pis, ~0u);
	snprint(p->unit.name, sizeof p->unit.name, "sdC%d", unit);
	if(spinfor(r, Ptfd, Tfdbsy|Tfddrq, 0, Readyms) < 0){
		say(c, "the disk stays busy", i);
		goto stop;
	}
	/*
	 * The signature is the device's first FIS (10.1.2): a controller
	 * firmware has never started may take it only once FIS receive is
	 * on (QEMU's does), so it's looked at now and not before.
	 */
	if(r32(r, Psig) != Sigata){
		say(c, "not a disk", i);
		goto stop;
	}
	c->port[i] = p;
	w32(r, Pie, Isdhrs|Ispss|Isdss|Issdbs|Iserrs);
	w32(r, Pcmd, r32(r, Pcmd) | Cmdst);
	if(identify(p) < 0){
		say(c, "IDENTIFY failed", i);
		goto stop;
	}
	p->unit.bio = ahcibio;
	p->unit.ctlr = p;
	if(sdadd(&p->unit) == 0)
		return;
stop:
	/* not a disk #S has: stopped, its page given back once it can't be used */
	c->port[i] = nil;
	w32(r, Pie, 0);
	if(c->failed || portstop(r, 1) < 0){
		ctlrfail(c);
		return;
	}
	w32(r, Pis, ~0u);
	pagefree(pg);
	free(p);
}

/*
 * Take the HBA from the firmware, if it says it has it (10.6.3): ask,
 * give it 25 ms to let go, and 2 s more if it says it's busy.
 */
static void
handoff(Ctlr *c)
{
	volatile u8 *r;

	r = c->r;
	if((r32(r, Cap2) & Cap2boh) == 0)
		return;
	w32(r, Bohc, r32(r, Bohc) | Bohcoos);
	if(spinfor(r, Bohc, Bohcbos, 0, 25) < 0 && (r32(r, Bohc) & Bohcbb))
		spinfor(r, Bohc, Bohcbos, 0, 2000);
	if(r32(r, Bohc) & Bohcbos)
		print("torch: ahci %d.%d.%d: the firmware won't let go of it; taken anyway\n",
			c->pci->bdf >> 8, (c->pci->bdf >> 3) & 31, c->pci->bdf & 7);
}

/*
 * Every port the firmware may have left running, idled before the
 * controller is let use memory or interrupt (10.1.2, step 3): not
 * processing commands, not receiving FISes into memory that is now the
 * kernel's, no interrupts asked for and none pending. -1 if one won't stop.
 */
static int
idle(Ctlr *c, u32 pi, int nport)
{
	volatile u8 *r;
	int i;

	for(i = 0; i < nport; i++){
		if((pi & 1u<<i) == 0)
			continue;
		r = portregs(c, i);
		w32(r, Pie, 0);
		if(portstop(r, 1) < 0){
			say(c, "won't stop", i);
			return -1;
		}
		w32(r, Pserr, ~0u);
		w32(r, Pis, ~0u);
	}
	w32(c->r, Is, ~0u);
	return 0;
}

void
ahciprobe(Pcidev *pci)
{
	static int nunit;
	Ctlr *c;
	u32 pi;
	int i, nport, base;

	if(pci->ccrb != 0x01 || pci->ccru != 0x06 || pci->ccrp != 0x01)
		return;
	if(pci->mem[5].bar == 0 || pci->mem[5].io || pci->mem[5].size < 0x100){
		print("torch: ahci %d.%d.%d: no registers\n", pci->bdf >> 8, (pci->bdf >> 3) & 31, pci->bdf & 7);
		return;
	}
	if((c = malloc(sizeof *c)) == nil)
		return;
	c->pci = pci;
	pcienable(pci);
	if((c->r = vmap(pci->mem[5].bar, pci->mem[5].size)) == nil){
		free(c);
		return;
	}
	pci->driver = "ahci";
	w32(c->r, Ghc, r32(c->r, Ghc) | Ghcae);
	handoff(c);
	c->cap = r32(c->r, Cap);
	pi = r32(c->r, Pi);

	/* the ports implemented whose registers are all there; numbered from base whatever becomes of them */
	nport = 0;
	for(i = 0; i < 32; i++)
		if((pi & 1u<<i) && 0x100 + 0x80*(u64)(i+1) <= pci->mem[5].size)
			nport = i+1;
	base = nunit;
	nunit += nport;

	if(idle(c, pi, nport) < 0){
		ctlrfail(c);
		return;
	}
	pcimaster(pci, 1);
	if(!bootflag("ahci", "poll"))
		c->intr = pciintrenable(pci, ahciintr, c, "ahci") == 0;
	if(c->intr)
		w32(c->r, Ghc, r32(c->r, Ghc) | Ghcie);
	for(i = 0; i < nport && !c->failed; i++)
		if(pi & 1u<<i)
			portinit(c, i, base + i);
}
