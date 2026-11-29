#include <u.h>
#include <libc.h>
#include <bio.h>
#include <flate.h>

/*
 * gzip [-cv] [-1...-9] [file...]: files compressed (RFC 1952), file into
 * file.gz, beside it; -c, or with no files, to standard output.
 */

static int cflag, vflag, level = 6;
static char *status;

typedef struct In In;
struct In {
	int	fd;
	u32	crc;
	vlong	n;
	char	err[ERRMAX];	/* a read that failed: why */
};

static int
rd(void *v, void *buf, int n)
{
	In *in;

	in = v;
	n = read(in->fd, buf, n);
	if(n < 0){
		snprint(in->err, sizeof in->err, "%r");
		return -1;
	}
	in->crc = crc32(in->crc, buf, n);
	in->n += n;
	return n;
}

static int
wr(void *v, void *buf, int n)
{
	return Bwrite(v, buf, n);
}

static void
put32(Biobuf *out, u32 v)
{
	for(int i = 0; i < 4; i++)
		Bputc(out, v>>8*i & 0xFF);
}

static int
gzip(char *name, int fd, u32 mtime, char *oname, int ofd)
{
	static In in;
	Biobuf out;
	char *base;
	vlong size;

	Binit(&out, ofd, OWRITE);
	base = strrchr(name, '/');
	base = base != nil ? base+1 : name;
	/* magic, deflate, whether there's a name, the time, as small as can be or as quick, a system not known */
	Bputc(&out, 0x1F);
	Bputc(&out, 0x8B);
	Bputc(&out, 8);
	Bputc(&out, base[0] != 0 ? 8 : 0);
	put32(&out, mtime);
	Bputc(&out, level == 9 ? 2 : level == 1 ? 4 : 0);
	Bputc(&out, 255);
	if(base[0] != 0)
		Bwrite(&out, base, strlen(base) + 1);
	memset(&in, 0, sizeof in);
	in.fd = fd;
	if(deflate(&out, wr, level, &in, rd) < 0){
		if(in.err[0] != 0)
			fprint(2, "gzip: %s: %s\n", name[0] != 0 ? name : "<stdin>", in.err);
		else
			fprint(2, "gzip: %s: %r\n", oname);
		return -1;
	}
	put32(&out, in.crc);
	put32(&out, in.n);
	size = Boffset(&out);
	if(Bterm(&out) < 0){
		fprint(2, "gzip: %s: %r\n", oname);
		return -1;
	}
	if(vflag)
		fprint(2, "%s: %lld to %lld\n", name[0] != 0 ? name : "<stdin>", in.n, size);
	return 0;
}

static void
file(char *name)
{
	Dir d, nd;
	char *oname;
	u32 mtime, mode;
	int fd, ofd, r;

	if((fd = open(name, OREAD)) < 0 || dirfstat(fd, &d) < 0){
		fprint(2, "gzip: %s: %r\n", name);
		status = "errors";
		if(fd >= 0)
			close(fd);
		return;
	}
	mtime = d.mtime;
	mode = d.mode;
	if(mode & DMDIR){
		fprint(2, "gzip: %s: is a directory\n", name);
		status = "errors";
		close(fd);
		return;
	}
	if(cflag)
		r = gzip(name, fd, mtime, "<stdout>", 1);
	else{
		if((oname = smprint("%s.gz", name)) == nil)
			sysfatal("out of memory");
		if((ofd = create(oname, OWRITE, mode & 0777)) < 0){
			fprint(2, "gzip: %s: %r\n", oname);
			r = -1;
		}else{
			r = gzip(name, fd, mtime, oname, ofd);
			nulldir(&nd);
			nd.mtime = mtime;
			if(r == 0)
				dirfwstat(ofd, &nd);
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
	ARGBEGIN{
	case 'c':
		cflag = 1;
		break;
	case 'v':
		vflag = 1;
		break;
	case '1':
	case '2':
	case '3':
	case '4':
	case '5':
	case '6':
	case '7':
	case '8':
	case '9':
		level = ARGC() - '0';
		break;
	default:
		fprint(2, "usage: gzip [-cv] [-1...-9] [file...]\n");
		exits("usage");
	}ARGEND
	if(argc == 0 && gzip("", 0, time(nil), "<stdout>", 1) < 0)
		status = "errors";
	for(; argc > 0; argc--, argv++)
		file(*argv);
	exits(status);
}
