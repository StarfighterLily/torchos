/*
 * stdio.c: C's streams over file descriptors (stdio.h). A FILE has one
 * buffer, used for reading or for writing, whichever came last: changing
 * from writing to reading flushes it, from reading to writing seeks back
 * over what was read ahead. Standard output is line-buffered when it is
 * the console, standard error unbuffered. Every FILE is on a list, so
 * fflush(NULL) and exit flush them all.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/wait.h>
#include "sys9.h"

enum {
	Fread	= 1<<0,		/* opened for reading */
	Fwrite	= 1<<1,		/* for writing */
	Feof	= 1<<2,
	Ferr	= 1<<3,
	Fmybuf	= 1<<4,		/* the buffer is malloc's, to free */
	Fwriting = 1<<5,	/* the buffer holds what's to be written */
	Fstd	= 1<<6,		/* stdin, stdout or stderr: not freed */
	Fknown	= 1<<7,		/* the buffering mode has been decided */
};

static FILE	sin = {0, Fread|Fstd, _IOFBF, NULL, 0, NULL, NULL, NULL, EOF, 0, NULL};
static FILE	sout = {1, Fwrite|Fstd, _IOFBF, NULL, 0, NULL, NULL, NULL, EOF, 0, &sin};
static FILE	serr = {2, Fwrite|Fstd|Fknown, _IONBF, NULL, 0, NULL, NULL, NULL, EOF, 0, &sout};
FILE	*stdin = &sin;
FILE	*stdout = &sout;
FILE	*stderr = &serr;
static FILE	*files = &serr;

static FILE*
newfile(int fd, int flags)
{
	FILE *f;

	if((f = calloc(1, sizeof *f)) == NULL){
		errno = ENOMEM;
		return NULL;
	}
	f->fd = fd;
	f->flags = flags;
	f->mode = _IOFBF;
	f->unget = EOF;
	f->next = files;
	files = f;
	return f;
}

static void
unlink1(FILE *f)
{
	FILE **l;

	for(l = &files; *l != NULL; l = &(*l)->next)
		if(*l == f){
			*l = f->next;
			return;
		}
}

/* the buffer, made on first use; standard output's mode decided then */
static int
getbuf(FILE *f)
{
	if((f->flags & Fknown) == 0){
		f->flags |= Fknown;
		if(f == stdout && isatty(1))
			f->mode = _IOLBF;
	}
	if(f->buf != NULL || f->mode == _IONBF)
		return 0;
	if((f->buf = malloc(BUFSIZ)) == NULL){
		f->mode = _IONBF;
		return 0;
	}
	f->size = BUFSIZ;
	f->flags |= Fmybuf;
	f->rp = f->re = f->wp = f->buf;
	return 0;
}

static int
parsemode(const char *mode, int *flags)
{
	int o;

	switch(*mode){
	case 'r':
		o = O_RDONLY;
		*flags = Fread;
		break;
	case 'w':
		o = O_WRONLY|O_CREAT|O_TRUNC;
		*flags = Fwrite;
		break;
	case 'a':
		o = O_WRONLY|O_CREAT|O_APPEND;
		*flags = Fwrite;
		break;
	default:
		return -1;
	}
	for(mode++; *mode != 0; mode++)
		switch(*mode){
		case '+':
			o = (o & ~O_ACCMODE) | O_RDWR;
			*flags = Fread|Fwrite;
			break;
		case 'x':
			o |= O_EXCL;
			break;
		case 'e':
			o |= O_CLOEXEC;
			break;
		}
	return o;
}

FILE*
fopen(const char *name, const char *mode)
{
	int o, fd, flags;
	FILE *f;

	if((o = parsemode(mode, &flags)) < 0){
		errno = EINVAL;
		return NULL;
	}
	if((fd = open(name, o, 0666)) < 0)
		return NULL;
	if((f = newfile(fd, flags)) == NULL)
		close(fd);
	return f;
}

FILE*
fdopen(int fd, const char *mode)
{
	int flags;

	if(parsemode(mode, &flags) < 0){
		errno = EINVAL;
		return NULL;
	}
	if(*mode == 'a')
		_setappend(fd, 1);
	return newfile(fd, flags);
}

FILE*
freopen(const char *name, const char *mode, FILE *f)
{
	int o, fd, flags;

	fflush(f);
	if((o = parsemode(mode, &flags)) < 0){
		errno = EINVAL;
		return NULL;
	}
	if(name == NULL){
		f->flags = (f->flags & ~(Fread|Fwrite|Feof|Ferr|Fwriting)) | flags;
		return f;
	}
	if((fd = open(name, o, 0666)) < 0)
		return NULL;
	if(fd != f->fd){
		dup2(fd, f->fd);
		close(fd);
	}
	f->flags = (f->flags & ~(Fread|Fwrite|Feof|Ferr|Fwriting)) | flags;
	f->rp = f->re = f->wp = f->buf;
	f->unget = EOF;
	return f;
}

/* write out what the buffer holds */
static int
flushout(FILE *f)
{
	unsigned char *p;
	ssize_t n;

	if((f->flags & Fwriting) == 0)
		return 0;
	for(p = f->buf; p < f->wp; p += n)
		if((n = write(f->fd, p, f->wp - p)) <= 0){
			f->flags |= Ferr;
			f->wp = f->buf;
			return EOF;
		}
	f->wp = f->buf;
	f->flags &= ~Fwriting;
	return 0;
}

/* give back what was read ahead, so the descriptor is where the program thinks it is */
static void
dropin(FILE *f)
{
	long ahead;

	ahead = (f->re - f->rp) + (f->unget != EOF);
	if(ahead > 0)
		_SEEK(f->fd, -ahead, SEEK_CUR);	/* a pipe can't: what was read ahead is lost to others */
	f->rp = f->re = f->buf;
	f->unget = EOF;
}

int
fflush(FILE *f)
{
	int r;

	if(f == NULL){
		r = 0;
		for(f = files; f != NULL; f = f->next)
			if((f->flags & Fwriting) && flushout(f) == EOF)
				r = EOF;
		return r;
	}
	if(f->flags & Fwriting)
		return flushout(f);
	if((f->flags & Fread) && f->rp != f->re)
		dropin(f);
	return 0;
}

void
_stdioexit(void)
{
	fflush(NULL);
}

int
fclose(FILE *f)
{
	int r;

	r = fflush(f);
	if(close(f->fd) < 0)
		r = EOF;
	unlink1(f);
	if(f->flags & Fmybuf)
		free(f->buf);
	if(f->flags & Fstd){
		f->buf = NULL;
		f->flags = 0;
		return r;
	}
	free(f);
	return r;
}

int
setvbuf(FILE *f, char *buf, int mode, size_t size)
{
	if(mode != _IOFBF && mode != _IOLBF && mode != _IONBF)
		return -1;
	fflush(f);
	if(f->flags & Fmybuf)
		free(f->buf);
	f->flags = (f->flags & ~Fmybuf) | Fknown;
	f->mode = mode;
	f->buf = NULL;
	f->size = 0;
	if(mode != _IONBF && buf != NULL && size > 0){
		f->buf = (unsigned char*)buf;
		f->size = size;
	}
	f->rp = f->re = f->wp = f->buf;
	return 0;
}

void
setbuf(FILE *f, char *buf)
{
	setvbuf(f, buf, buf != NULL ? _IOFBF : _IONBF, BUFSIZ);
}

int
fileno(FILE *f)
{
	return f->fd;
}

/* ready to read: what's buffered for writing goes first */
static int
toread(FILE *f)
{
	if((f->flags & Fread) == 0){
		f->flags |= Ferr;
		errno = EBADF;
		return EOF;
	}
	if(f->flags & Fwriting)
		if(flushout(f) == EOF)
			return EOF;
	/* reading from a terminal: what's waiting to be printed (a prompt) first */
	if(f == stdin && (stdout->flags & Fwriting) && stdout->mode == _IOLBF)
		flushout(stdout);
	return 0;
}

static int
fill(FILE *f)
{
	ssize_t n;

	getbuf(f);
	if(f->buf == NULL){
		unsigned char c;
		n = read(f->fd, &c, 1);
		if(n <= 0)
			goto end;
		return c;
	}
	n = read(f->fd, f->buf, f->size);
	if(n <= 0)
		goto end;
	f->rp = f->buf;
	f->re = f->buf + n;
	return *f->rp++;
end:
	if(n < 0){
		f->flags |= Ferr;
		_syserr();
	}else
		f->flags |= Feof;
	return EOF;
}

int
fgetc(FILE *f)
{
	int c;

	if(f->unget != EOF){
		c = f->unget;
		f->unget = EOF;
		return c;
	}
	if(f->rp < f->re)
		return *f->rp++;
	if(toread(f) == EOF)
		return EOF;
	return fill(f);
}

int
getc(FILE *f)
{
	return fgetc(f);
}

int
getchar(void)
{
	return fgetc(stdin);
}

int
ungetc(int c, FILE *f)
{
	if(c == EOF || f->unget != EOF)
		return EOF;
	if(f->rp > f->buf && f->rp[-1] == c)
		f->rp--;
	else
		f->unget = (unsigned char)c;
	f->flags &= ~Feof;
	return (unsigned char)c;
}

char*
fgets(char *s, int n, FILE *f)
{
	int c, i;

	if(n <= 0)
		return NULL;
	i = 0;
	while(i < n - 1){
		if((c = fgetc(f)) == EOF)
			break;
		s[i++] = c;
		if(c == '\n')
			break;
	}
	if(i == 0)
		return NULL;
	s[i] = 0;
	return s;
}

ssize_t
getdelim(char **line, size_t *n, int delim, FILE *f)
{
	size_t i;
	char *nl;
	int c;

	if(*line == NULL || *n == 0){
		*n = 128;
		if((*line = malloc(*n)) == NULL){
			errno = ENOMEM;
			return -1;
		}
	}
	i = 0;
	for(;;){
		if((c = fgetc(f)) == EOF)
			break;
		if(i + 2 > *n){
			if((nl = realloc(*line, *n * 2)) == NULL){
				errno = ENOMEM;
				return -1;
			}
			*line = nl;
			*n *= 2;
		}
		(*line)[i++] = c;
		if(c == delim)
			break;
	}
	if(i == 0)
		return -1;
	(*line)[i] = 0;
	return i;
}

ssize_t
getline(char **line, size_t *n, FILE *f)
{
	return getdelim(line, n, '\n', f);
}

size_t
fread(void *v, size_t size, size_t nmemb, FILE *f)
{
	unsigned char *p;
	size_t want, got, k;
	ssize_t n;
	int c;

	want = size * nmemb;
	if(want == 0)
		return 0;
	p = v;
	got = 0;
	if(f->unget != EOF){
		p[got++] = f->unget;
		f->unget = EOF;
	}
	while(got < want){
		if(f->rp < f->re){
			k = f->re - f->rp;
			if(k > want - got)
				k = want - got;
			memcpy(p + got, f->rp, k);
			f->rp += k;
			got += k;
			continue;
		}
		if(toread(f) == EOF)
			break;
		/* a large read goes straight to the caller */
		if(want - got >= BUFSIZ){
			n = read(f->fd, p + got, want - got);
			if(n <= 0){
				if(n < 0){
					f->flags |= Ferr;
					_syserr();
				}else
					f->flags |= Feof;
				break;
			}
			got += n;
			continue;
		}
		if((c = fill(f)) == EOF)
			break;
		p[got++] = c;
	}
	return got / size;
}

/* ready to write: what was read ahead is given back */
static int
towrite(FILE *f)
{
	if((f->flags & Fwrite) == 0){
		f->flags |= Ferr;
		errno = EBADF;
		return EOF;
	}
	if((f->flags & Fread) && (f->rp != f->re || f->unget != EOF))
		dropin(f);
	getbuf(f);
	if((f->flags & Fwriting) == 0){
		f->wp = f->buf;
		f->rp = f->re = f->buf;
		f->flags |= Fwriting;
	}
	return 0;
}

size_t
fwrite(const void *v, size_t size, size_t nmemb, FILE *f)
{
	const unsigned char *p;
	size_t n, k;
	ssize_t w;

	n = size * nmemb;
	if(n == 0)
		return 0;
	if(towrite(f) == EOF)
		return 0;
	p = v;
	if(f->buf == NULL){
		for(k = 0; k < n; k += w)
			if((w = write(f->fd, p + k, n - k)) <= 0){
				f->flags |= Ferr;
				return k / size;
			}
		f->flags &= ~Fwriting;
		return nmemb;
	}
	for(k = 0; k < n; ){
		if(f->wp == f->buf + f->size && flushout(f) == EOF)
			return k / size;
		f->flags |= Fwriting;
		w = f->buf + f->size - f->wp;
		if((size_t)w > n - k)
			w = n - k;
		memcpy(f->wp, p + k, w);
		f->wp += w;
		k += w;
	}
	if(f->mode == _IOLBF && memchr(p, '\n', n) != NULL)
		if(flushout(f) == EOF)
			return 0;
	return nmemb;
}

int
fputc(int c, FILE *f)
{
	unsigned char b;

	b = c;
	if(f->buf != NULL && (f->flags & Fwriting) && f->mode == _IOFBF && f->wp < f->buf + f->size){
		*f->wp++ = b;
		return b;
	}
	if(fwrite(&b, 1, 1, f) != 1)
		return EOF;
	return b;
}

int
putc(int c, FILE *f)
{
	return fputc(c, f);
}

int
putchar(int c)
{
	return fputc(c, stdout);
}

int
fputs(const char *s, FILE *f)
{
	size_t n;

	n = strlen(s);
	if(fwrite(s, 1, n, f) != n)
		return EOF;
	return 0;
}

int
puts(const char *s)
{
	if(fputs(s, stdout) == EOF || fputc('\n', stdout) == EOF)
		return EOF;
	return 0;
}

off_t
ftello(FILE *f)
{
	long long pos;

	if((pos = _SEEK(f->fd, 0, SEEK_CUR)) < 0)
		return _syserr();
	if(f->flags & Fwriting)
		return pos + (f->wp - f->buf);
	return pos - (f->re - f->rp) - (f->unget != EOF);
}

long
ftell(FILE *f)
{
	return ftello(f);
}

int
fseeko(FILE *f, off_t off, int whence)
{
	if(f->flags & Fwriting){
		if(flushout(f) == EOF)
			return -1;
	}else if(whence == SEEK_CUR)
		off -= (f->re - f->rp) + (f->unget != EOF);
	f->rp = f->re = f->wp = f->buf;
	f->unget = EOF;
	if(_SEEK(f->fd, off, whence) < 0)
		return _syserr();
	f->flags &= ~Feof;
	return 0;
}

int
fseek(FILE *f, long off, int whence)
{
	return fseeko(f, off, whence);
}

void
rewind(FILE *f)
{
	fseeko(f, 0, SEEK_SET);
	f->flags &= ~Ferr;
}

int
fgetpos(FILE *f, fpos_t *pos)
{
	off_t o;

	if((o = ftello(f)) < 0)
		return -1;
	*pos = o;
	return 0;
}

int
fsetpos(FILE *f, const fpos_t *pos)
{
	return fseeko(f, *pos, SEEK_SET);
}

int
feof(FILE *f)
{
	return (f->flags & Feof) != 0;
}

int
ferror(FILE *f)
{
	return (f->flags & Ferr) != 0;
}

void
clearerr(FILE *f)
{
	f->flags &= ~(Feof|Ferr);
}

void flockfile(FILE *f) { (void)f; }
void funlockfile(FILE *f) { (void)f; }
int ftrylockfile(FILE *f) { (void)f; return 0; }

FILE*
popen(const char *cmd, const char *mode)
{
	int p[2], reading;
	pid_t pid;
	FILE *f;

	if(mode[0] != 'r' && mode[0] != 'w'){
		errno = EINVAL;
		return NULL;
	}
	reading = mode[0] == 'r';
	if(pipe(p) < 0){
		_syserr();
		return NULL;
	}
	switch(pid = fork()){
	case -1:
		_syserr();
		close(p[0]);
		close(p[1]);
		return NULL;
	case 0:
		/* the child execs or _exits, so the parent's buffers are never written twice */
		dup2(p[1], reading ? 1 : 0);
		close(p[0]);
		close(p[1]);
		execl("/bin/rc", "rc", "-c", cmd, (char*)NULL);
		_exit(127);
	}
	close(p[1]);
	if((f = newfile(p[0], reading ? Fread : Fwrite)) == NULL){
		close(p[0]);
		return NULL;
	}
	f->pid = pid;
	return f;
}

int
pclose(FILE *f)
{
	pid_t pid;
	int status;

	pid = f->pid;
	fclose(f);
	if(pid <= 0)
		return _seterr(ECHILD);
	if(waitpid(pid, &status, 0) < 0)
		return -1;
	return status;
}

static int	ntmp;

char*
tmpnam(char *s)
{
	static char buf[L_tmpnam];

	if(s == NULL)
		s = buf;
	snprintf(s, L_tmpnam, "%s/t%d.%d", P_tmpdir, getpid(), ntmp++);
	return s;
}

/* removed when it's closed, by the kernel (ORCLOSE) */
FILE*
tmpfile(void)
{
	char name[L_tmpnam];
	FILE *f;
	int fd;

	tmpnam(name);
	if((fd = _CREATE(name, _ORDWR|_ORCLOSE|_OEXCL, 0600)) < 0){
		_syserr();
		return NULL;
	}
	if((f = newfile(fd, Fread|Fwrite)) == NULL)
		close(fd);
	return f;
}

int
mkstemp(char *tmpl)
{
	size_t n;
	char *x;
	int fd, i, k, v;

	n = strlen(tmpl);
	if(n < 6 || strcmp(tmpl + n - 6, "XXXXXX") != 0)
		return _seterr(EINVAL);
	x = tmpl + n - 6;
	for(i = 0; i < 100; i++){
		v = getpid() * 7919 + ntmp++ * 104729 + i;
		for(k = 0; k < 6; k++){
			x[k] = "abcdefghijklmnopqrstuvwxyz0123456789"[v % 36];
			v /= 36;
		}
		if((fd = _CREATE(tmpl, _ORDWR|_OEXCL, 0600)) >= 0)
			return fd;
	}
	return _syserr();
}

char*
mktemp(char *tmpl)
{
	int fd;

	if((fd = mkstemp(tmpl)) < 0){
		*tmpl = 0;
		return tmpl;
	}
	close(fd);
	remove(tmpl);
	return tmpl;
}

/* the directory part and the last element; "." for a name without a slash */
static void
splitpath(const char *path, char *dir, size_t n, const char **base)
{
	const char *s;

	if((s = strrchr(path, '/')) == NULL){
		snprintf(dir, n, ".");
		*base = path;
		return;
	}
	if(s == path)
		snprintf(dir, n, "/");
	else
		snprintf(dir, n, "%.*s", (int)(s - path), path);
	*base = s + 1;
}

/* a copy of one file to another name, its mode kept */
static int
copyfile(const char *from, const char *to)
{
	char buf[8192];
	_Dir d;
	int in, out;
	ssize_t n;

	if(_DIRSTAT(from, &d) < 0)
		return _syserr();
	if(d.mode & _DMDIR)
		return _seterr(EXDEV);
	if((in = _OPEN(from, _OREAD)) < 0)
		return _syserr();
	if((out = _CREATE(to, _OWRITE, d.mode & 0777)) < 0){
		close(in);
		return _syserr();
	}
	while((n = read(in, buf, sizeof buf)) > 0)
		if(write(out, buf, n) != n){
			n = -1;
			break;
		}
	close(in);
	close(out);
	if(n < 0)
		return _syserr();
	return 0;
}

/*
 * 9P renames only within a directory (a wstat of the name); a new name
 * there replaces what had it. Into another directory the file is copied
 * and the old one removed, as mv does.
 */
int
rename(const char *from, const char *to)
{
	char fdir[1024], tdir[1024];
	const char *fbase, *tbase;
	_Dir d;

	splitpath(from, fdir, sizeof fdir, &fbase);
	splitpath(to, tdir, sizeof tdir, &tbase);
	if(strcmp(fdir, tdir) != 0){
		if(copyfile(from, to) < 0)
			return -1;
		if(remove(from) < 0)
			return _syserr();
		return 0;
	}
	if(strcmp(fbase, tbase) == 0)
		return 0;
	if(_DIRSTAT(from, &d) < 0)
		return _syserr();
	remove(to);
	_NULLDIR(&d);
	d.name = (char*)tbase;
	if(_DIRWSTAT(from, &d) < 0)
		return _syserr();
	return 0;
}
