#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #P, the platform (docs/files.md, "Devices"): what the machine is made
 * of, as the kernel found it at boot. So far pci, the PCI functions
 * (pci.c). Owed: cputype, cpus, irqs, power, acpi/ and platformctl.
 */

enum {
	Qdir,
	Qpci,
};

static Dirtab platdir[] = {
	{".",		{Qdir, 0, QTDIR},	0,	DMDIR|0555},
	{"pci",		{Qpci, 0, QTFILE},	0,	0444},
};

static Chan*
platattach(char *spec)
{
	return devattach('P', spec);
}

static Chan*
platwalk(Chan *c, char *name)
{
	return devwalk(c, name, platdir, nelem(platdir), devgen);
}

static int
platstat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, platdir, nelem(platdir), devgen);
}

static Chan*
platopen(Chan *c, int omode)
{
	return devopen(c, omode, platdir, nelem(platdir), devgen);
}

static void
platclose(Chan *c)
{
	USED(c);
}

static long
platread(Chan *c, void *buf, long n, vlong off)
{
	switch((int)c->qid.path){
	case Qdir:
		return devdirread(c, buf, n, platdir, nelem(platdir), devgen);
	case Qpci:
		return pciread(buf, n, off);
	}
	error(Egreg);
}

static long
platwrite(Chan *c, void *buf, long n, vlong off)
{
	USED(c);
	USED(buf);
	USED(n);
	USED(off);
	error(Eperm);
}

Dev platdevtab = {
	.dc = 'P',
	.name = "platform",
	.attach = platattach,
	.walk = platwalk,
	.stat = platstat,
	.open = platopen,
	.create = devcreate,
	.close = platclose,
	.read = platread,
	.write = platwrite,
	.remove = devremove,
	.wstat = devwstat,
};
