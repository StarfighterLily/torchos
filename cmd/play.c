#include <u.h>
#include <libc.h>

/*
 * play [file.wav ...]: WAV files played through /dev/audio (audio(3)),
 * one after another; with none, standard input. The samples are PCM, 8 or
 * 16 bits, one channel or two, made 16-bit stereo; the rate is set in
 * /dev/audioctl for each file that has another, and put back at the end.
 */

enum {
	Bufsize	= 16*1024,
	Maxrate	= 1000000,
};

static uchar in[Bufsize];
static uchar out[4*Bufsize];	/* an 8-bit mono sample becomes four bytes */
static int origrate = -1;	/* audioctl's before anything was played, if it's been changed */

static noreturn void
usage(void)
{
	fprint(2, "usage: play [file.wav ...]\n");
	exits("usage");
}

/* n bytes, as many reads as it takes: -1 if the file ends first */
static int
readn1(int fd, uchar *b, long n)
{
	long got, r;

	for(got = 0; got < n; got += r)
		if((r = read(fd, b + got, n - got)) <= 0)
			return -1;
	return 0;
}

static u32
le(uchar *p, int n)
{
	u32 v;

	for(v = 0; n > 0; n--)
		v = v<<8 | p[n-1];
	return v;
}

/* the rate audioctl has, or -1 */
static int
getrate(void)
{
	char buf[256], *p;
	int fd, n;

	if((fd = open("/dev/audioctl", OREAD)) < 0)
		return -1;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if(n <= 0)
		return -1;
	buf[n] = 0;
	if(strncmp(buf, "rate ", 5) != 0)
		return -1;
	p = buf + 5;
	return strtol(p, nil, 10);
}

static int
setrate(int rate)
{
	char msg[32];
	int fd, n;

	if((fd = open("/dev/audioctl", OWRITE)) < 0)
		return -1;
	n = snprint(msg, sizeof msg, "rate %d", rate);
	n = write(fd, msg, n) == n ? 0 : -1;
	close(fd);
	return n;
}

typedef struct Fmt Fmt;
struct Fmt {
	int	chans;
	int	bits;
	int	rate;
	u32	len;		/* of the data; ~0 if it goes on to the end */
};

/* past a WAV file's header to its data: nil, or what's wrong */
static char*
header(int fd, Fmt *f)
{
	uchar h[40];
	u32 n, tag;
	int gotfmt;

	if(readn1(fd, h, 12) < 0 || memcmp(h, "RIFF", 4) != 0 || memcmp(h+8, "WAVE", 4) != 0)
		return "not a WAV file";
	gotfmt = 0;
	for(;;){
		if(readn1(fd, h, 8) < 0)
			return "no data in it";
		n = le(h+4, 4);
		if(memcmp(h, "data", 4) == 0){
			if(!gotfmt)
				return "data before its format";
			f->len = n;
			return nil;
		}
		if(memcmp(h, "fmt ", 4) == 0){
			if(n < 16 || n > sizeof h)
				return "a format it doesn't know";
			if(readn1(fd, h, n + (n & 1)) < 0)
				return "cut short";
			tag = le(h, 2);
			if(tag == 0xfffe && n >= 26)		/* WAVE_FORMAT_EXTENSIBLE: its subformat's GUID begins with the tag */
				tag = le(h+24, 2);
			f->chans = le(h+2, 2);
			f->rate = le(h+4, 4);
			f->bits = le(h+14, 2);
			if(tag != 1)
				return "not PCM";
			if(f->chans < 1 || f->chans > 2 || (f->bits != 8 && f->bits != 16))
				return "not 8 or 16 bits, in one channel or two";
			if(f->rate <= 0 || f->rate > Maxrate)
				return "no such rate";
			gotfmt = 1;
			continue;
		}
		/* another chunk: passed over, a read at a time since this may be a pipe */
		for(n += n & 1; n > 0; n -= n < sizeof in ? n : sizeof in)
			if(readn1(fd, in, n < sizeof in ? n : sizeof in) < 0)
				return "cut short";
	}
}

/* n bytes of samples as 16-bit stereo in out; how many bytes that is */
static long
convert(Fmt *f, long n)
{
	long i, k;
	int s;

	k = 0;
	for(i = 0; i + f->chans * f->bits/8 <= n; i += f->chans * f->bits/8){
		for(int c = 0; c < 2; c++){
			int j = c < f->chans ? c : 0;
			if(f->bits == 8)
				s = (in[i+j] - 128) << 8;
			else
				s = (short)(in[i+2*j] | in[i+2*j+1]<<8);
			out[k++] = s;
			out[k++] = s >> 8;
		}
	}
	return k;
}

static int
play(int fd, char *name)
{
	Fmt f;
	char *e;
	long n, want, frame, have, k;
	int afd, rate;

	if((e = header(fd, &f)) != nil){
		fprint(2, "play: %s: %s\n", name, e);
		return -1;
	}
	rate = getrate();
	if(rate < 0){
		fprint(2, "play: /dev/audioctl: %r\n");
		return -1;
	}
	if(rate != f.rate){
		if(setrate(f.rate) < 0){
			fprint(2, "play: %s: rate %d: %r\n", name, f.rate);
			return -1;
		}
		if(origrate < 0)
			origrate = rate;
	}
	if((afd = open("/dev/audio", OWRITE)) < 0){
		fprint(2, "play: /dev/audio: %r\n");
		return -1;
	}
	frame = f.chans * f.bits/8;
	have = 0;
	for(;;){
		want = sizeof in - have;
		if(f.len != ~0u && (u32)want > f.len)
			want = f.len;
		if(want == 0 && have == 0)
			break;
		n = want > 0 ? read(fd, in + have, want) : 0;
		if(n < 0){
			fprint(2, "play: %s: %r\n", name);
			break;
		}
		if(f.len != ~0u)
			f.len -= n;
		have += n;
		if(n == 0 && have < frame)
			break;
		k = convert(&f, have);
		if(write(afd, out, k) != k){
			fprint(2, "play: /dev/audio: %r\n");
			close(afd);
			return -1;
		}
		n = have - have / frame * frame;	/* part of a frame, kept for the next read */
		memmove(in, in + have - n, n);
		have = n;
	}
	close(afd);
	return 0;
}

void
main(int argc, char **argv)
{
	int fd, i, bad;

	ARGBEGIN{
	default:
		usage();
	}ARGEND
	bad = 0;
	if(argc == 0)
		bad = play(0, "standard input") < 0;
	for(i = 0; i < argc; i++){
		if((fd = open(argv[i], OREAD)) < 0){
			fprint(2, "play: %s: %r\n", argv[i]);
			bad = 1;
			continue;
		}
		if(play(fd, argv[i]) < 0)
			bad = 1;
		close(fd);
	}
	if(origrate >= 0)
		setrate(origrate);
	exits(bad ? "errors" : nil);
}
