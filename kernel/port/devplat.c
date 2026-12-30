#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #P, the platform (docs/files.md, "Devices"): what the machine is made
 * of, as the kernel found it at boot. So far pci, the PCI functions
 * (pci.c); cputype, what its CPUs are, and cpus, which of them run;
 * power, the battery and the like, and the machine's end; and boot/, the
 * files the loader loaded, for inst to copy.
 * Owed: irqs, acpi/ and platformctl.
 */

enum {
	Qdir,
	Qpci,
	Qcputype,
	Qcpus,
	Qpower,
	Qboot,
	Qbootfile,	/* and on: the kernel's file, then each module */

	Powermax = 512,
	Typemax	= 512,
	Cpuline	= 48,		/* a line of cpus */
};

static Dirtab platdir[] = {
	{".",		{Qdir, 0, QTDIR},	0,	DMDIR|0555},
	{"pci",		{Qpci, 0, QTFILE},	0,	0444},
	{"cputype",	{Qcputype, 0, QTFILE},	0,	0444},
	{"cpus",	{Qcpus, 0, QTFILE},	0,	0444},
	{"power",	{Qpower, 0, QTFILE},	0,	0660},
	{"boot",	{Qboot, 0, QTDIR},	0,	DMDIR|0555},
};

/* boot/'s file i: the kernel's, then the modules; nil past them */
static Module*
bootfile(int i)
{
	if(bootinfo->kfile.len != 0){
		if(i == 0)
			return &bootinfo->kfile;
		i--;
	}
	return i < bootinfo->nmods ? &bootinfo->mods[i] : nil;
}

static char*
basename(char *path)
{
	char *s;

	for(s = path; *path != 0; path++)
		if(*path == '/')
			s = path+1;
	return s;
}

static int
platgen(Chan *c, char *name, Dirtab *tab, int ntab, int i, Dir *dp)
{
	Module *f;

	if(c->qid.path != Qboot && c->qid.path < Qbootfile)
		return devgen(c, name, tab, ntab, i, dp);
	if(i == DEVDOTDOT){
		devdir(c, tab[0].qid, "#P", 0, eve, DMDIR|0555, dp);
		return 1;
	}
	if(name != nil){
		for(i = 0; (f = bootfile(i)) != nil; i++)
			if(strcmp(basename(f->name), name) == 0)
				break;
	}
	if((f = bootfile(i)) == nil)
		return -1;
	devdir(c, (Qid){Qbootfile + i, 0, QTFILE}, basename(f->name), f->len, eve, 0444, dp);
	return 1;
}

static Chan*
platattach(char *spec)
{
	return devattach('P', spec);
}

static Chan*
platwalk(Chan *c, char *name)
{
	return devwalk(c, name, platdir, nelem(platdir), platgen);
}

static int
platstat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, platdir, nelem(platdir), platgen);
}

static Chan*
platopen(Chan *c, int omode)
{
	return devopen(c, omode, platdir, nelem(platdir), platgen);
}

static void
platclose(Chan *c)
{
	USED(c);
}

/* a line for each CPU that runs, by the number the rest of the system knows it by, then the others the loader found */
static long
cpusread(char *buf, long n, vlong off)
{
	char *tmp;
	int i, j, k, size;
	long r;

	size = (Maxmach + bootinfo->ncpus) * Cpuline + 1;
	if((tmp = malloc(size)) == nil)
		error(Enomem);
	tmp[0] = 0;
	k = 0;
	for(i = 0; i < Maxmach; i++)
		if(machs[i] != nil)
			k += snprint(tmp + k, size - k, "cpu %d id %llu\n", i, archcpuid(i));
	for(j = 0; j < bootinfo->ncpus; j++){
		for(i = 0; i < Maxmach; i++)
			if(machs[i] != nil && archcpuid(i) == bootinfo->cpus[j].id)
				break;
		if(i == Maxmach)
			k += snprint(tmp + k, size - k, "parked id %llu\n", bootinfo->cpus[j].id);
	}
	if(waserror()){
		free(tmp);
		nexterror();
	}
	r = readstr(off, buf, n, tmp);
	poperror();
	free(tmp);
	return r;
}

static void
powerctl(void *arg, int nf, char **f, char *line)
{
	USED(arg);
	if(nf == 1 && strcmp(f[0], "off") == 0)
		poweroff();
	if(nf == 1 && strcmp(f[0], "reboot") == 0)
		reboot();
	errorf("unknown control message: %s", line);
}

static long
platread(Chan *c, void *buf, long n, vlong off)
{
	char state[Powermax], type[Typemax];
	Module *f;

	if(c->qid.path >= Qbootfile){
		if((f = bootfile(c->qid.path - Qbootfile)) == nil)
			error(Egreg);
		if(off < 0 || (u64)off >= f->len)
			return 0;
		if((u64)n > f->len - off)
			n = f->len - off;
		memmove(buf, (uchar*)f->va + off, n);
		return n;
	}
	switch((int)c->qid.path){
	case Qdir:
	case Qboot:
		return devdirread(c, buf, n, platdir, nelem(platdir), platgen);
	case Qpci:
		return pciread(buf, n, off);
	case Qcputype:
		type[archcputype(type, sizeof type)] = 0;
		return readstr(off, buf, n, type);
	case Qcpus:
		return cpusread(buf, n, off);
	case Qpower:
		state[archpower(state, sizeof state)] = 0;
		return ctlread(c, buf, n, off, state, "off\nreboot\n");
	}
	error(Egreg);
}

static long
platwrite(Chan *c, void *buf, long n, vlong off)
{
	USED(off);
	if(c->qid.path != Qpower)
		error(Eperm);
	ctlwrite(c, buf, n, powerctl, nil);
	return n;
}

Dev platdevtab = {
	.dc = 'P',
	.name = "platform",
	.init = archpowerinit,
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
