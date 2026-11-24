#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * exec (docs/abi.md, "Executables", "What a program starts with").
 *
 * The new program is made complete beside the old one, so a failure leaves
 * the caller running with an error: the file's image found in the image
 * cache or read into it (image.c, which checks the ELF), its data copied
 * on write from the image's, the stack built with the arguments and Tos.
 * Only then are the old segments let go.
 */

enum {
	Maxargs	= 1*MB,		/* exec's arguments together, strings and pointers */
	Maxhash	= 128,		/* a #! line */
};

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
	Image *volatile img;
	char hbuf[Maxhash+1], *interp;
	uintptr sp, argvp, tosva, strva, entry;
	usize strsize;
	long n;
	Tos tos;
	Fgrp *f;

	memset((void*)ns, 0, sizeof ns);
	c = nil;
	hargv = nil;
	uargv = nil;
	img = nil;
	if(waserror()){
		for(int i = 0; i < Nseg; i++)
			putseg(ns[i]);
		imageput(img);
		cclose(c);
		free(hargv);
		free(uargv);
		nexterror();
	}

	c = namec(path, Aopen, OEXEC, 0);
	if(c->qid.type & QTDIR)
		error(Eisdir);
	/* a program in the image cache is an executable: nothing of it need be read */
	img = imageget(c, 0);
	if(img == nil){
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
		img = imageget(c, 1);
	}
	imageread(img, c);

	/* the arguments: they must fit, together, before anything is made */
	strsize = 0;
	for(int i = 0; i < argc; i++){
		strsize += strlen(argv[i]) + 1;
		if(strsize + (argc+1)*sizeof(uintptr) > Maxargs)
			error(Etoobig);
	}

	ns[Stext] = img->text;
	incref(&img->text->ref);
	if(img->data != nil)
		ns[Sdata] = dupseg(img->data);
	ns[Sbss] = newseg(Sbss, img->bss, img->ebss, up->plimit);
	entry = img->entry;

	/* the stack's top, from high to low: Tos, the strings, argv, then the stack pointer */
	ns[Sstack] = newseg(Sstack, USTKTOP - USTKSIZE, USTKTOP, up->plimit);
	tosva = USTKTOP - sizeof(Tos);
	strva = tosva - strsize;
	argvp = (strva - (argc+1)*sizeof(uintptr)) & ~(uintptr)15;
	sp = argvp;
	strsize = (USTKTOP - PGTRUNC(sp)) >> PGSHIFT;	/* the stack's pages so far */
	if(strsize > ns[Sstack]->ncommit)
		segcommit(ns[Sstack], strsize - ns[Sstack]->ncommit);	/* arguments past Stackcommit */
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
	imageput(img);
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
	for(int i = 0; i < Nseg; i++){
		up->seg[i] = ns[i];
		if(ns[i] != nil)
			segsettle(ns[i], up);	/* made before a limit set meanwhile moved up (adopt didn't see them) */
	}
	up->tos = tosva;
	f = up->fgrp;
	for(int i = 0; i <= f->maxfd; i++)
		if(f->fd[i] != nil && (f->fd[i]->flag & CCEXEC))
			kclose(i);
	uregexec(up->ureg, entry, sp, argc, argvp, tosva);
}
