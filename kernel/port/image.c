#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * The image cache (docs/kernel.md, "Images: shared text"): V6's text
 * table, Plan 9's image cache. An executable, known by its Chan's device,
 * tree and qid (the version too, so a program written while cached gets a
 * new image), keeps the segments read from it: the text, which every
 * process running it shares whole, and the initialised data as the file
 * has it, which each exec takes copy-on-write. So a program already in the
 * cache is exec'd without reading the file at all.
 *
 * The cache holds a reference on each segment, and they stay when the
 * last process running the program ends. What they committed stays
 * committed while they are cached, so a fault still always finds a
 * frame; an image nobody is running is dropped when commit would
 * otherwise fail (imagereclaim, least recently used first), and when its
 * file has a newer version.
 *
 * The list is guarded by imagelock, a spin lock, since commit may ask for
 * a reclaim holding a segment's QLock. An image is read under its own
 * QLock, so one slow file server holds up only the execs of its programs.
 *
 * The file is a static ELF64 executable (docs/abi.md, "Executables";
 * design.md D6): PT_LOAD segments, one readable and executable, at most
 * one readable and writable with BSS past its file part; PT_NOTE, PT_PHDR
 * and PT_GNU_STACK are passed over. Anything else is refused.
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
	PtNote	= 4,
	PtPhdr	= 6,
	PtGnustack = 0x6474e551,	/* says the stack isn't executable, which it never is */
	PfX	= 1,
	PfW	= 2,

	Maxphdr	= 16,
	Nimage	= 256,		/* images kept beyond those running: their tables are the kernel's, uncounted */
};

extern int archelfmachine;

static Lock imagelock;
static Image *images;		/* most recently used first */
static int nimage;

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
		case PtGnustack:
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

/* img's segments from the file c; on an error, none */
static void
imageload(Image *img, Chan *c)
{
	uchar hdr[sizeof(Ehdr) + Maxphdr*sizeof(Phdr)];
	Ehdr *e;
	Phdr *ph, *text, *data;

	if(waserror()){
		putseg(img->text);
		putseg(img->data);
		img->text = img->data = nil;
		nexterror();
	}
	readall(c, hdr, sizeof(Ehdr), 0);
	e = (Ehdr*)hdr;
	if(e->phnum > Maxphdr)
		error(Ebadexec);
	ph = (Phdr*)(hdr + sizeof(Ehdr));
	readall(c, ph, e->phnum * sizeof(Phdr), e->phoff);
	checkelf(e, ph, &text, &data);

	img->text = newseg(Stext, PGTRUNC(text->vaddr), PGROUND(text->vaddr + text->memsz), nil);	/* the machine's */
	loadseg(img->text, c, text);
	img->bss = img->ebss = img->text->top;
	if(data != nil){
		img->data = newseg(Sdata, PGTRUNC(data->vaddr), PGROUND(data->vaddr + data->filesz), nil);
		loadseg(img->data, c, data);
		img->bss = img->data->top;
		img->ebss = PGROUND(data->vaddr + data->memsz);
	}
	img->entry = e->entry;
	poperror();
}

static int
unused(Image *img)
{
	return img->busy == 0 && (img->text == nil || __atomic_load_n(&img->text->ref.ref, __ATOMIC_ACQUIRE) == 1);
}

static void
imageunlink(Image *img)
{
	Image **l;

	for(l = &images; *l != img; l = &(*l)->next)
		;
	*l = img->next;
	nimage--;
}

/* the cache's references go, and the pages with them unless a process still runs it; img is unlinked */
static void
imagefree(Image *img)
{
	putseg(img->text);
	putseg(img->data);
	free(img);
}

/* the least recently used image nobody runs, unlinked; nil if there's none. imagelock is held */
static Image*
lastunused(void)
{
	Image *i, *last;

	last = nil;
	for(i = images; i != nil; i = i->next)
		if(unused(i))
			last = i;
	if(last != nil)
		imageunlink(last);
	return last;
}

/*
 * The image for the file c is, busy (imageput lets it go), or nil if
 * there is none and !make. A made one has no segments until imageread.
 * Unused images of older versions of the file go, and past Nimage the
 * least recently used one nobody runs: the segments' maps and tables
 * aren't committed, so the cache can't be let grow without end.
 */
Image*
imageget(Chan *c, int make)
{
	Image *img, *dead, *i, **l, *nimg;

	nimg = nil;
	if(make){
		nimg = malloc(sizeof *nimg);
		if(nimg == nil)
			error(Enomem);
		memset(nimg, 0, sizeof *nimg);
		nimg->type = c->type;
		nimg->dev = c->dev;
		nimg->qid = c->qid;
	}
	img = dead = nil;
	ilock(&imagelock);
	for(l = &images; (i = *l) != nil; ){
		if(i->type == c->type && i->dev == c->dev && i->qid.path == c->qid.path){
			if(i->qid.vers == c->qid.vers)
				img = i;
			else if(unused(i)){
				*l = i->next;
				nimage--;
				i->next = dead;
				dead = i;
				continue;
			}
		}
		l = &i->next;
	}
	if(img != nil){
		imageunlink(img);	/* to the front */
		nimage++;
	}else if(nimg != nil){
		img = nimg;
		nimg = nil;
		nimage++;
		if(nimage > Nimage && (i = lastunused()) != nil){
			i->next = dead;
			dead = i;
		}
	}
	if(img != nil){
		img->next = images;
		images = img;
		img->busy++;
	}
	iunlock(&imagelock);
	free(nimg);
	while((i = dead) != nil){
		dead = i->next;
		imagefree(i);
	}
	return img;
}

/* img's segments, read from c if they aren't yet; error if they can't be */
void
imageread(Image *img, Chan *c)
{
	qlock(&img->lk);
	if(waserror()){
		qunlock(&img->lk);
		nexterror();
	}
	if(img->text == nil)
		imageload(img, c);
	poperror();
	qunlock(&img->lk);
}

/* no longer busy; an image whose file couldn't be read goes with its last exec */
void
imageput(Image *img)
{
	int dead;

	if(img == nil)
		return;
	ilock(&imagelock);
	dead = --img->busy == 0 && img->text == nil;
	if(dead)
		imageunlink(img);
	iunlock(&imagelock);
	if(dead)
		free(img);
}

/* drop the least recently used image nobody runs: 1 if there was one */
int
imagereclaim(void)
{
	Image *last;

	ilock(&imagelock);
	last = lastunused();
	iunlock(&imagelock);
	if(last == nil)
		return 0;
	imagefree(last);
	return 1;
}

static usize
imagepages(Image *img)
{
	return (img->text != nil ? img->text->ncommit : 0) + (img->data != nil ? img->data->ncommit : 0);
}

/*
 * How many images are cached, the pages they hold, and of those the pages
 * of images no process runs, which commit can have back.
 */
int
imagestat(usize *npages, usize *nunused)
{
	Image *img;
	int n;

	*npages = *nunused = 0;
	ilock(&imagelock);
	n = nimage;
	for(img = images; img != nil; img = img->next){
		*npages += imagepages(img);
		if(unused(img))
			*nunused += imagepages(img);
	}
	iunlock(&imagelock);
	return n;
}
