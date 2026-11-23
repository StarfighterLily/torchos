#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * exec (docs/abi.md, "Executables", "What a program starts with").
 *
 * The new program is made complete beside the old one, so a failure leaves
 * the caller running with an error: the file is checked, its text and
 * data read into new segments, the stack built with the arguments and Tos.
 * Only then are the old segments let go.
 *
 * An ELF64 executable, static (D6): PT_LOAD segments, one readable and
 * executable, at most one readable and writable with BSS past its file
 * part; an optional PT_NOTE. Anything else is refused.
 */

typedef struct Ehdr Ehdr;
struct Ehdr {
	uchar	ident[16];
	u16	type;
	u16	machine;
	u32	version;
	u64	entry;
	u64	phoff;
	u64	shoff;
	u32	flags;
	u16	ehsize;
	u16	phentsize;
	u16	phnum;
	u16	shentsize;
	u16	shnum;
	u16	shstrndx;
};

typedef struct Phdr Phdr;
struct Phdr {
	u32	type;
	u32	flags;
	u64	offset;
	u64	vaddr;
	u64	paddr;
	u64	filesz;
	u64	memsz;
	u64	align;
};

enum {
	EtExec	= 2,
	PtLoad	= 1,
	PtDynamic = 2,
	PtInterp = 3,
	PtNote	= 4,
	PtPhdr	= 6,
	PtTls	= 7,
	PfX	= 1,
	PfW	= 2,
	PfR	= 4,

	Maxphdr	= 16,
	Maxargs	= 1*MB,		/* exec's arguments together, strings and pointers */
	Maxhash	= 128,		/* a #! line */
};

extern int archelfmachine;

/* n bytes at off, all of them, or Ebadexec */
static void
readall(Chan *c, void *buf, long n, vlong off)
{
	long r;

	while(n > 0){
		r = devtab[c->type]->read(c, buf, n, off);
		if(r <= 0)
			error(Ebadexec);
		buf = (uchar*)buf + r;
		n -= r;
		off += r;
	}
}

/* a segment of the file at [vaddr, vaddr+filesz), zeros after, into s */
static void
loadseg(Segment *s, Chan *c, Phdr *ph)
{
	uintptr va, end;
	vlong off;
	Page **slot, *p;
	long n, skip;

	end = ph->vaddr + ph->filesz;
	for(va = PGTRUNC(ph->vaddr); va < s->top; va += PGSIZE){
		slot = segslot(s, va, 1);	/* first: if it fails, there's no page to lose */
		p = pagealloc(0, Ouser);
		if(p == nil)
			error(Enomem);
		memset(pageva(p), 0, PGSIZE);
		*slot = p;
		if(va >= end)
			continue;
		skip = va < ph->vaddr ? ph->vaddr - va : 0;
		n = PGSIZE - skip;
		if(va + skip + n > end)
			n = end - (va + skip);
		off = ph->offset + (va + skip - ph->vaddr);
		readall(c, (uchar*)pageva(p) + skip, n, off);
	}
}

/* copy n bytes to va in a segment not yet anyone's, making its pages */
static void
segwrite(Segment *s, uintptr va, void *src, usize n)
{
	Page **slot;
	usize k;

	while(n > 0){
		slot = segslot(s, PGTRUNC(va), 1);
		if(*slot == nil){
			*slot = pagealloc(0, Ouser);
			if(*slot == nil)
				error(Enomem);
			memset(pageva(*slot), 0, PGSIZE);
		}
		k = PGSIZE - (va & (PGSIZE-1));
		if(k > n)
			k = n;
		memmove((uchar*)pageva(*slot) + (va & (PGSIZE-1)), src, k);
		src = (uchar*)src + k;
		va += k;
		n -= k;
	}
}

static void
checkelf(Ehdr *e, Phdr *ph, Phdr **text, Phdr **data)
{
	Phdr *p;

	if(memcmp(e->ident, "\x7f" "ELF", 4) != 0 || e->ident[4] != 2 || e->ident[5] != 1)
		error(Ebadexec);		/* not ELF, not 64-bit, not little-endian */
	if(e->type != EtExec || e->machine != archelfmachine || e->phentsize != sizeof(Phdr))
		error(Ebadexec);
	if(e->phnum == 0 || e->phnum > Maxphdr)
		error(Ebadexec);
	*text = *data = nil;
	for(p = ph; p < ph + e->phnum; p++){
		switch(p->type){
		case PtLoad:
			break;
		case PtNote:
		case PtPhdr:
		case 0x6474e551:		/* PT_GNU_STACK: says the stack isn't executable, which it never is */
			continue;
		default:
			error(Ebadexec);	/* PT_INTERP, PT_DYNAMIC, PT_TLS... */
		}
		if((p->flags & (PfW|PfX)) == (PfW|PfX) || p->memsz < p->filesz)
			error(Ebadexec);
		if((p->vaddr & (PGSIZE-1)) != (p->offset & (PGSIZE-1)))
			error(Ebadexec);
		if(p->vaddr < UTZERO || p->vaddr + p->memsz > USEGTOP || p->vaddr + p->memsz < p->vaddr)
			error(Ebadexec);
		if(p->flags & PfX){
			if(*text != nil)
				error(Ebadexec);
			*text = p;
		}else{
			if(*data != nil)
				error(Ebadexec);
			*data = p;
		}
	}
	if(*text == nil || e->entry < (*text)->vaddr || e->entry >= (*text)->vaddr + (*text)->filesz)
		error(Ebadexec);
	if(*data != nil && PGTRUNC((*data)->vaddr) < PGROUND((*text)->vaddr + (*text)->memsz))
		error(Ebadexec);		/* data below or across the text */
}

/*
 * #!interp [arg]: the arguments become interp [arg] path argv[1...]. buf
 * holds the file's first bytes.
 */
static char**
hashbang(char *buf, long n, char *path, char **argv, int *argcp, char **interp)
{
	char *p, *e, **nargv;
	int argc, k;

	e = memchr(buf, '\n', n < Maxhash ? n : Maxhash);
	if(e == nil)
		error(Ebadexec);
	*e = 0;
	for(p = buf + 2; *p == ' ' || *p == '\t'; p++)
		;
	*interp = p;
	while(*p != 0 && *p != ' ' && *p != '\t')
		p++;
	argc = *argcp;
	nargv = malloc((argc + 4) * sizeof nargv[0]);
	if(nargv == nil)
		error(Enomem);
	k = 0;
	nargv[k++] = *interp;
	if(*p != 0){
		*p++ = 0;
		while(*p == ' ' || *p == '\t')
			p++;
		if(*p != 0){
			nargv[k++] = p;
			for(e = p; *e != 0 && *e != ' ' && *e != '\t'; e++)
				;
			*e = 0;
		}
	}
	nargv[k++] = path;
	for(int i = 1; i < argc; i++)
		nargv[k++] = argv[i];
	nargv[k] = nil;
	*argcp = k;
	return nargv;
}

/* the last element of a path */
static char*
basename(char *path)
{
	char *p, *s;

	s = path;
	for(p = path; *p != 0; p++)
		if(*p == '/' && p[1] != 0)
			s = p + 1;
	return s;
}

void
kexec(char *path, char **argv, int argc)
{
	Chan *volatile c;
	Segment *volatile ns[Nseg];
	char **volatile hargv;
	uintptr *volatile uargv;
	char hbuf[Maxhash+1], *interp;
	uchar hdr[sizeof(Ehdr) + Maxphdr*sizeof(Phdr)];
	Ehdr *e;
	Phdr *ph, *text, *data;
	uintptr sp, argvp, tosva, strva, dend;
	usize strsize;
	long n;
	Tos tos;
	Fgrp *f;

	memset((void*)ns, 0, sizeof ns);
	c = nil;
	hargv = nil;
	uargv = nil;
	if(waserror()){
		for(int i = 0; i < Nseg; i++)
			putseg(ns[i]);
		cclose(c);
		free(hargv);
		free(uargv);
		nexterror();
	}

	c = namec(path, Aopen, OEXEC, 0);
	if(c->qid.type & QTDIR)
		error(Eisdir);
	n = devtab[c->type]->read(c, hbuf, Maxhash, 0);
	if(n >= 2 && hbuf[0] == '#' && hbuf[1] == '!'){
		hbuf[n] = 0;
		hargv = hashbang(hbuf, n, path, argv, &argc, &interp);
		argv = hargv;
		cclose(c);
		c = nil;
		c = namec(interp, Aopen, OEXEC, 0);
		path = interp;
	}

	n = devtab[c->type]->read(c, hdr, sizeof(Ehdr), 0);
	if(n < (long)sizeof(Ehdr))
		error(Ebadexec);
	e = (Ehdr*)hdr;
	if(e->phnum > Maxphdr)
		error(Ebadexec);
	ph = (Phdr*)(hdr + sizeof(Ehdr));
	readall(c, ph, e->phnum * sizeof(Phdr), e->phoff);
	checkelf(e, ph, &text, &data);

	/* the arguments: they must fit, together, before anything is made */
	strsize = 0;
	for(int i = 0; i < argc; i++){
		strsize += strlen(argv[i]) + 1;
		if(strsize + (argc+1)*sizeof(uintptr) > Maxargs)
			error(Etoobig);
	}

	ns[Stext] = newseg(Stext, PGTRUNC(text->vaddr), PGROUND(text->vaddr + text->memsz));
	loadseg(ns[Stext], c, text);
	dend = ns[Stext]->top;
	if(data != nil){
		ns[Sdata] = newseg(Sdata, PGTRUNC(data->vaddr), PGROUND(data->vaddr + data->filesz));
		loadseg(ns[Sdata], c, data);
		dend = PGROUND(data->vaddr + data->memsz);
		ns[Sbss] = newseg(Sbss, ns[Sdata]->top, dend);
	}else
		ns[Sbss] = newseg(Sbss, dend, dend);

	/* the stack's top, from high to low: Tos, the strings, argv, then the stack pointer */
	ns[Sstack] = newseg(Sstack, USTKTOP - USTKSIZE, USTKTOP);
	tosva = USTKTOP - sizeof(Tos);
	strva = tosva - strsize;
	argvp = (strva - (argc+1)*sizeof(uintptr)) & ~(uintptr)15;
	sp = argvp;
	if(stackgrow(ns[Sstack], sp) < 0)
		error(Enomem);		/* arguments past Stackcommit */
	uargv = malloc((argc+1) * sizeof(uintptr));
	if(uargv == nil)
		error(Enomem);
	for(int i = 0; i < argc; i++){
		n = strlen(argv[i]) + 1;
		segwrite(ns[Sstack], strva, argv[i], n);
		uargv[i] = strva;
		strva += n;
	}
	uargv[argc] = 0;
	segwrite(ns[Sstack], argvp, uargv, (argc+1) * sizeof(uintptr));
	memset(&tos, 0, sizeof tos);
	tos.pid = up->pid;
	tos.cyclefreq = cyclefreq;
	segwrite(ns[Sstack], tosva, &tos, sizeof tos);

	/* no going back: the old program goes */
	poperror();
	cclose(c);
	kstrcpy(up->name, basename(path), KNAMELEN);
	free(hargv);
	free(uargv);
	up->notify = 0;
	up->notified = 0;
	up->noteureg = 0;
	fpureset();
	freesegs(up);
	flushmmu();
	for(int i = 0; i < Nseg; i++)
		up->seg[i] = ns[i];
	up->tos = tosva;
	f = up->fgrp;
	for(int i = 0; i <= f->maxfd; i++)
		if(f->fd[i] != nil && (f->fd[i]->flag & CCEXEC))
			kclose(i);
	uregexec(up->ureg, e->entry, sp, argc, argvp, tosva);
}
