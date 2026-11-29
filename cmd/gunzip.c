#include <u.h>
#include <libc.h>
#include <bio.h>
#include <flate.h>

/*
 * gunzip [-cgtv] [file...]: what gzip made, uncompressed (RFC 1952):
 * file.gz into file, beside it (a .tgz into a .tar); -c, or with no
 * files, to standard output; -t nowhere, to see that it's whole. Several
 * one after another are one; zeros after the last are passed over, and
 * with -g so is whatever else there is (the rest of a disk, say).
 */

static int cflag, gflag, tflag, vflag;
static char *status;

typedef struct Out Out;
struct Out {
	int	fd;		/* -1: nowhere */
	u32	crc;
	vlong	n;
	char	err[ERRMAX];
};

static int
get(void *v)
{
	return Bgetc(v);
}

static int
wr(void *v, void *buf, int n)
{
	Out *o;

	o = v;
	o->crc = crc32(o->crc, buf, n);
	o->n += n;
	if(o->fd >= 0 && write(o->fd, buf, n) != n){
		snprint(o->err, sizeof o->err, "%r");
		return -1;
	}
	return n;
}

/* a little-endian number of n bytes; the end of the file sets *eof */
static u32
number(Biobuf *in, int n, int *eof)
{
	u32 v;
	int c;

	v = 0;
	for(int i = 0; i < n; i++){
		if((c = Bgetc(in)) < 0)
			*eof = 1;
		v |= (u32)(c & 0xFF) << 8*i;
	}
	return v;
}

/* past a string and its 0 */
static void
string(Biobuf *in, int *eof)
{
	int c;

	while((c = Bgetc(in)) != 0)
		if(c < 0){
			*eof = 1;
			break;
		}
}

/* one gzip member, its first byte read; nil, or what's wrong */
static char*
member(Biobuf *in, Out *out, u32 *mtime)
{
	static char why[ERRMAX];
	int eof, flags, n;
	u32 crc, len;

	eof = 0;
	if(Bgetc(in) != 0x8B)
		return "not in gzip format";
	if(Bgetc(in) != 8)
		return "compressed in a way not known";
	flags = number(in, 1, &eof);
	*mtime = number(in, 4, &eof);
	number(in, 2, &eof);
	if(flags & 0xE0)
		return "has features not known";
	if(flags & 4)
		for(n = number(in, 2, &eof); n > 0 && !eof; n--)
			number(in, 1, &eof);
	if(flags & 8)
		string(in, &eof);
	if(flags & 16)
		string(in, &eof);
	if(flags & 2)
		number(in, 2, &eof);
	if(eof)
		return "ends early";
	out->crc = 0;
	out->n = 0;
	if(inflate(out, wr, in, get) < 0){
		if(out->err[0] != 0)
			return out->err;
		snprint(why, sizeof why, "%r");
		return why;
	}
	crc = number(in, 4, &eof);
	len = number(in, 4, &eof);
	if(eof)
		return "ends early";
	if(crc != out->crc || len != (u32)out->n)
		return "damaged: the check doesn't match";
	return nil;
}

/* fd uncompressed to ofd; the time it says it was written into *mtime */
static int
gunzip(char *name, int fd, int ofd, u32 *mtime)
{
	static Out out;
	Biobuf in;
	char *err;
	vlong total;
	u32 t;
	int c, first;

	Binit(&in, fd, OREAD);
	memset(&out, 0, sizeof out);
	out.fd = ofd;
	total = 0;
	err = nil;
	*mtime = 0;
	for(first = 1; (c = Bgetc(&in)) >= 0; first = 0){
		if(!first && c == 0)
			continue;
		if(c != 0x1F && gflag && !first)
			break;
		if(c != 0x1F){
			err = first ? "not in gzip format" : "something not in gzip format after the end";
			break;
		}
		t = 0;
		if((err = member(&in, &out, &t)) != nil)
			break;
		if(first)
			*mtime = t;
		total += out.n;
	}
	if(first && err == nil)
		err = "is empty";
	if(err != nil){
		fprint(2, "gunzip: %s: %s\n", name, err);
		return -1;
	}
	if(vflag)
		fprint(2, "%s: %lld to %lld\n", name, Boffset(&in), total);
	return 0;
}

/* where name.gz goes, malloc'd; nil if its name doesn't say */
static char*
outname(char *name)
{
	char *s;
	long n;

	n = strlen(name);
	if(n > 3 && strcmp(name + n-3, ".gz") == 0 && name[n-4] != '/'){
		if((s = strdup(name)) == nil)
			sysfatal("out of memory");
		s[n-3] = 0;
		return s;
	}
	if(n > 4 && strcmp(name + n-4, ".tgz") == 0 && name[n-5] != '/'){
		if((s = strdup(name)) == nil)
			sysfatal("out of memory");
		strcpy(s + n-4, ".tar");
		return s;
	}
	return nil;
}

static void
file(char *name)
{
	Dir d;
	char *oname;
	u32 mtime, mode;
	int fd, ofd, r;

	if((fd = open(name, OREAD)) < 0 || dirfstat(fd, &d) < 0){
		fprint(2, "gunzip: %s: %r\n", name);
		status = "errors";
		if(fd >= 0)
			close(fd);
		return;
	}
	mode = d.mode & 0777;
	if(cflag || tflag)
		r = gunzip(name, fd, tflag ? -1 : 1, &mtime);
	else if((oname = outname(name)) == nil){
		fprint(2, "gunzip: %s: not named .gz or .tgz\n", name);
		r = -1;
	}else{
		if((ofd = create(oname, OWRITE, mode)) < 0){
			fprint(2, "gunzip: %s: %r\n", oname);
			r = -1;
		}else{
			r = gunzip(name, fd, ofd, &mtime);
			nulldir(&d);
			d.mtime = mtime;
			if(r == 0 && mtime != 0)
				dirfwstat(ofd, &d);
			close(ofd);
			if(r < 0)
				remove(oname);
		}
		free(oname);
	}
	close(fd);
	if(r < 0)
		status = "errors";
}

void
main(int argc, char *argv[])
{
	u32 mtime;

	ARGBEGIN{
	case 'c':
		cflag = 1;
		break;
	case 'g':
		gflag = 1;
		break;
	case 't':
		tflag = 1;
		break;
	case 'v':
		vflag = 1;
		break;
	default:
		fprint(2, "usage: gunzip [-cgtv] [file...]\n");
		exits("usage");
	}ARGEND
	if(argc == 0 && gunzip("<stdin>", 0, tflag ? -1 : 1, &mtime) < 0)
		status = "errors";
	for(; argc > 0; argc--, argv++)
		file(*argv);
	exits(status);
}
