#include <u.h>
#include <libc.h>
#include "disk.h"

/*
 * A disk of #S, or a file holding an image of one (disk(2)): its size and
 * its sectors, and what sector 0 says it has.
 */

u32
dget32(uchar *p)
{
	return p[0] | p[1]<<8 | p[2]<<16 | (u32)p[3]<<24;
}

uvlong
dget64(uchar *p)
{
	return dget32(p) | (uvlong)dget32(p+4) << 32;
}

void
dput16(uchar *p, u32 v)
{
	p[0] = v;
	p[1] = v>>8;
}

void
dput32(uchar *p, u32 v)
{
	dput16(p, v);
	dput16(p+2, v>>16);
}

void
dput64(uchar *p, uvlong v)
{
	dput32(p, v);
	dput32(p+4, v>>32);
}

/* there's nothing to do without them: a GUID that isn't random is another disk's */
void
randombytes(uchar *p, int n)
{
	int fd;

	if((fd = open("/dev/random", OREAD)) < 0 || read(fd, p, n) != n)
		sysfatal("/dev/random: %r");
	close(fd);
}

char*
diskspace(char *s, int n, uvlong b)
{
	if(b >= 10ULL<<30)
		snprint(s, n, "%llu GB", b>>30);
	else if(b >= 1ULL<<20)
		snprint(s, n, "%llu MB", b>>20);
	else
		snprint(s, n, "%llu KB", b>>10);
	return s;
}

/* what a transfer of n bytes gave, r: 0, or -1 and the error string with the place in it */
static int
moved(long r, long n, char *what, uvlong sect)
{
	char err[ERRMAX];

	if(r == n)
		return 0;
	strcpy(err, "the disk ends there");
	if(r < 0)
		errstr(err, sizeof err);
	werrstr("%s sector %llu: %s", what, sect, err);
	return -1;
}

int
diskrd(Disk *d, void *buf, long n, uvlong sect)
{
	return moved(pread(d->fd, buf, n, sect*d->secsize), n, "reading", sect);
}

int
diskwr(Disk *d, void *buf, long n, uvlong sect)
{
	return moved(pwrite(d->fd, buf, n, sect*d->secsize), n, "writing", sect);
}

int
diskctl(Disk *d, char *msg)
{
	int fd, r;

	if(d->ctl == nil)
		return 0;
	if((fd = open(d->ctl, OWRITE)) < 0)
		return -1;
	r = write(fd, msg, strlen(msg)) == (long)strlen(msg) ? 0 : -1;
	close(fd);
	return r;
}

/* the model and the size, from its ctl */
static int
readctl(Disk *d)
{
	char buf[2048], *line[32], *f[2], *p;
	int fd, i, k, nl;
	long n;

	if((fd = open(d->ctl, OREAD)) < 0)
		return -1;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if(n < 0)
		return -1;
	buf[n] = 0;
	nl = 0;
	for(p = buf; p != nil && *p != 0 && nl < (int)nelem(line); ){
		line[nl++] = p;
		if((p = strchr(p, '\n')) != nil)
			*p++ = 0;
	}
	for(i = 0; i < nl; i++){
		if(strncmp(line[i], "# model ", 8) == 0)
			snprint(d->model, sizeof d->model, "%s", line[i] + 8);
		else if(strncmp(line[i], "# sectors ", 10) == 0){
			f[0] = line[i] + 10;
			if((f[1] = strchr(f[0], ' ')) == nil)
				continue;
			for(k = 0; f[0][k] >= '0' && f[0][k] <= '9'; k++)
				d->nsect = d->nsect*10 + (f[0][k] - '0');
			d->secsize = atoi(f[1] + 1);
		}
	}
	if(d->nsect == 0 || d->secsize < 512 || (d->secsize & (d->secsize-1)) != 0){
		werrstr("its ctl doesn't say its size");
		return -1;
	}
	return 0;
}

/* an image of a disk: a file, with sectors of 512 bytes */
static int
imagesize(Disk *d)
{
	vlong n;

	if((n = seek(d->fd, 0, 2)) < 0)
		return -1;
	d->secsize = 512;
	d->nsect = n / 512;
	strcpy(d->model, "file");
	if(d->nsect == 0){
		werrstr("too small for a disk");
		return -1;
	}
	return 0;
}

int
diskopen(Disk *d, char *name)
{
	char err[ERRMAX];
	Dir dir;

	memset(d, 0, sizeof *d);
	d->fd = -1;
	if((d->name = strdup(name)) == nil)
		goto Nomem;
	if(strchr(name, '/') != nil){
		/* a disk of #S's by its file's name wouldn't have its sectors' size, nor would the kernel be told of a change */
		if(dirstat(name, &dir) >= 0 && dir.type == 'S'){
			werrstr("a disk is called by its name: sdC0");
			goto Bad;
		}
		d->data = strdup(name);
	}else{
		d->data = smprint("/dev/%s/data", name);
		if((d->ctl = smprint("/dev/%s/ctl", name)) == nil)
			goto Nomem;
	}
	if(d->data == nil)
		goto Nomem;
	if(d->ctl != nil && readctl(d) < 0)
		goto Bad;
	if((d->fd = open(d->data, OREAD)) < 0)
		goto Bad;
	if(d->ctl == nil && imagesize(d) < 0)
		goto Bad;
	if((d->mbr = malloc(d->secsize)) == nil)
		goto Nomem;
	if(diskrd(d, d->mbr, d->secsize, 0) < 0 || gptread(d) < 0)
		goto Bad;
	return 0;
Nomem:
	werrstr("no memory");
Bad:
	err[0] = 0;
	errstr(err, sizeof err);
	diskclose(d);
	errstr(err, sizeof err);
	return -1;
}

int
diskwrite(Disk *d)
{
	int fd;

	if((fd = open(d->data, ORDWR)) < 0)
		return -1;
	close(d->fd);
	d->fd = fd;
	return 0;
}

void
diskclose(Disk *d)
{
	if(d->fd >= 0)
		close(d->fd);
	free(d->name);
	free(d->data);
	free(d->ctl);
	free(d->mbr);
	free(d->g.a);
	free(d->g.part);
	memset(d, 0, sizeof *d);
	d->fd = -1;
}
