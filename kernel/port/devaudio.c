#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"

/*
 * #A, audio (docs/graphics.md, "Audio"): audio takes signed 16-bit
 * little-endian stereo samples and plays them; audioctl is the rate, the
 * volume and the output; audiostat counts.
 *
 * A driver gives a ring its hardware plays round and round, in fragments,
 * and calls audiointr when it may have finished one. Counts in bytes since
 * the play started say where things are: written, where the next byte goes;
 * fetched, where the hardware is; and played, the start of the fragment
 * it's in. Everything from played up to played plus the ring's length is
 * the writer's, but the fragment the hardware is in; each fragment behind
 * the hardware is cleared as it's left, so if the writer falls behind
 * (written < fetched) what plays is silence, and the writing goes on at
 * least a fragment ahead of the hardware.
 *
 * Without interrupts the counts still move: a writer waiting for room, or
 * a close waiting for the end, looks at the hardware every Pollms.
 *
 * A device that copies what it plays (virtio-sound) is given the ring a
 * fragment at a time by audiotake: there the hardware is in none of it, and
 * played and fetched are where the next fragment it takes begins.
 */

enum {
	Qdir,
	Qaudio,
	Qaudioctl,
	Qaudiostat,

	Pollms	= 20,
	Drainms	= 2000,		/* a close waits this long more than the ring would take to play */
	Bounce	= 4096,
	Defvolume = 70,
};

static Dirtab audiodir[] = {
	{".",		{Qdir, 0, QTDIR},	0,	DMDIR|0555},
	{"audio",	{Qaudio, 0, QTFILE},	0,	0220},
	{"audioctl",	{Qaudioctl, 0, QTFILE},	0,	0664},
	{"audiostat",	{Qaudiostat, 0, QTFILE}, 0,	0444},
};

/* as HDA numbers them, and its codecs' bits for them say */
int audiorates[Naudiorates] = {8000, 11025, 16000, 22050, 32000, 44100, 48000, 88200, 96000, 176400, 192000};

static Audio *audio;
static Lock al;		/* the counts, between writers and the interrupt */
static QLock wl;	/* the writer's: one write, or close, at a time */
static QLock ctll;	/* the driver's start, stop, volume and out; taken after wl */
static Rendez rz;
static int writing;	/* audio is open for writing */
static int playing;
static u64 written, fetched, played;
static u64 bytes;	/* written since boot */
static u64 underruns;
static int rate = 44100;
static int volume = Defvolume;
static uchar bounce[Bounce];	/* wl's: what's written, out of the writer's memory before al is taken */

static usize
ringlen(void)
{
	return audio->nfrag * audio->frag;
}

/*
 * al is held: played up to where the hardware is, clearing what it has
 * left. A position past the ring is a device's mistake, not believed.
 */
static void
update(void)
{
	usize pos, f, cur;

	if(!playing || audio->pos == nil)
		return;
	pos = audio->pos(audio);
	if(pos >= ringlen())
		return;
	f = pos / audio->frag;
	cur = (played / audio->frag) % audio->nfrag;
	/*
	 * More than half the ring on is taken as a little way back: some
	 * chipsets' positions lag the interrupt that says a fragment is done,
	 * and believed it would clear most of what's waiting to be played.
	 */
	if((f + audio->nfrag - cur) % audio->nfrag > (usize)audio->nfrag/2)
		return;
	while(cur != f){
		memset(audio->ring + cur*audio->frag, 0, audio->frag);
		played += audio->frag;
		cur = (cur + 1) % audio->nfrag;
	}
	fetched = played + pos % audio->frag;
}

void
audiointr(Audio *a)
{
	USED(a);
	ilock(&al);
	update();
	iunlock(&al);
	wakeup(&rz);
}

/*
 * A device that copies what it plays takes the next fragment, and behind it
 * it's cleared. With al held, so that no write is half in it.
 */
void
audiotake(Audio *a, uchar *buf)
{
	usize at;

	ilock(&al);
	at = played % ringlen();
	memmove(buf, a->ring + at, a->frag);
	memset(a->ring + at, 0, a->frag);
	played += a->frag;
	fetched = played;
	iunlock(&al);
	wakeup(&rz);
}

/* al is held: bytes written and not yet played */
static u64
buffered(void)
{
	if(!playing)
		return written;
	return written > fetched ? written - fetched : 0;
}

/* ctll is held, and the hardware stopped: what's written and not played dropped, and the ring made silent */
static void
discard(void)
{
	ilock(&al);
	bytes -= buffered();	/* written, never played */
	playing = 0;
	written = fetched = played = 0;
	iunlock(&al);
	memset(audio->ring, 0, ringlen());	/* not playing: no interrupt looks at it */
}

/* the hardware started on a full ring, or what there is of one; wl is held */
static void
start(void)
{
	qlock(&ctll);
	if(waserror()){
		qunlock(&ctll);
		nexterror();
	}
	/*
	 * playing only once it's begun: before, where the hardware says it is
	 * may be the last play's. The counts are stop's 0, or what a device that
	 * copies has taken as it started (dropped with the rest if it didn't).
	 */
	if(audio->start(audio, rate) < 0){
		discard();
		error("the audio device won't play");
	}
	ilock(&al);
	playing = 1;
	iunlock(&al);
	poperror();
	qunlock(&ctll);
}

/* the hardware stopped and the ring made silent, for the next play; wl is held */
static void
stop(void)
{
	qlock(&ctll);
	if(playing)
		audio->stop(audio);
	discard();
	qunlock(&ctll);
}

static int
roomy(void *a)
{
	USED(a);
	return !playing || written < played + ringlen();
}

static long
play(uchar *p, long n)
{
	usize room, k, at;
	long done;
	u64 last, since;

	done = 0;
	last = ~0ULL;
	since = 0;
	while(done < n){
		k = n - done;
		if(k > Bounce)
			k = Bounce;
		ilock(&al);
		update();
		room = played + ringlen() - written;
		iunlock(&al);
		if(room == 0){
			if(!playing){
				start();
				continue;
			}
			/* a device that has stopped is an answer, not a wait for ever */
			if(played != last){
				last = played;
				since = archns();
			}else if(archns() - since > (u64)Drainms*1000000)
				error("the audio device has stopped");
			tsleep(&rz, roomy, nil, Pollms);
			continue;
		}
		if(k > room)
			k = room;
		memmove(bounce, p + done, k);	/* the writer's memory, with no lock held */
		ilock(&al);
		update();
		if(playing && written < fetched){
			/* behind the hardware: go on after the fragment it's in (if it's in one), in step with the frames */
			written = played + (audio->pos != nil ? audio->frag : 0) + written % 4;
			underruns++;
		}
		room = played + ringlen() - written;
		if(k > room)
			k = room;
		at = written % ringlen();
		if(k > ringlen() - at)
			k = ringlen() - at;
		memmove(audio->ring + at, bounce, k);
		written += k;
		bytes += k;
		iunlock(&al);
		done += k;
	}
	return n;
}

/*
 * The hardware has gone the driver's tail of fragments past the last byte
 * written. Where it says it is is what it has fetched, which is ahead of
 * what's been heard by a FIFO, a codec's own buffer and its latency (or, for
 * a device that copies, by what it has taken): stopped at the last byte, the
 * end would be lost.
 */
static int
drained(void *a)
{
	USED(a);
	return !playing || played >= written + audio->tail*audio->frag;
}

/* the close of audio: what's written played to the end (unless that's interrupted, or takes too long), then stopped */
static void
drain(void)
{
	u64 limit;

	if(!waserror()){
		if(!playing && written > 0)
			start();
		limit = archns() + ((u64)ringlen() * 1000 / (rate * 4) + Drainms) * 1000000;
		for(;;){
			ilock(&al);
			update();
			iunlock(&al);
			if(drained(nil) || archns() > limit)
				break;
			tsleep(&rz, drained, nil, Pollms);
		}
		poperror();
	}
	stop();
}

static int
ntab(void)
{
	return audio != nil ? nelem(audiodir) : 1;
}

static Chan*
audioattach(char *spec)
{
	return devattach('A', spec);
}

static Chan*
audiowalk(Chan *c, char *name)
{
	return devwalk(c, name, audiodir, ntab(), devgen);
}

static int
audiostat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, audiodir, ntab(), devgen);
}

static Chan*
audioopen(Chan *c, int omode)
{
	c = devopen(c, omode, audiodir, ntab(), devgen);
	if(c->qid.path == Qaudio){
		ilock(&al);
		if(writing){
			iunlock(&al);
			c->flag &= ~COPEN;
			error(Einuse);
		}
		writing = 1;
		iunlock(&al);
	}
	return c;
}

static void
audioclose(Chan *c)
{
	if(c->qid.path != Qaudio || (c->flag & COPEN) == 0)
		return;
	qlock(&wl);
	drain();
	ilock(&al);
	writing = 0;
	iunlock(&al);
	qunlock(&wl);
}

static long
audioread(Chan *c, void *buf, long n, vlong off)
{
	char s[256], help[64];
	int k, i;
	u64 b;

	switch((int)c->qid.path){
	case Qdir:
		return devdirread(c, buf, n, audiodir, ntab(), devgen);
	case Qaudioctl:
		k = snprint(s, sizeof s, "rate %d\nvolume %d\nout %s\n# rates", rate, volume, audio->outs[audio->out]);
		for(i = 0; i < Naudiorates; i++)
			if(audio->rates & 1<<i)
				k += snprint(s + k, sizeof s - k, " %d", audiorates[i]);
		k += snprint(s + k, sizeof s - k, "\n# outs");
		for(i = 0; i < Maxaudioouts && audio->outs[i] != nil; i++)
			k += snprint(s + k, sizeof s - k, " %s", audio->outs[i]);
		snprint(s + k, sizeof s - k, "\n");
		snprint(help, sizeof help, "rate hz\nvolume 0-100\nout name\n");
		return ctlread(c, buf, n, off, s, help);
	case Qaudiostat:
		ilock(&al);
		update();
		b = buffered();
		snprint(s, sizeof s, "buffered %llu\nplayed %llu\nunderruns %llu\n", b, bytes - b, underruns);
		iunlock(&al);
		return readstr(off, buf, n, s);
	}
	error(Egreg);
}

/* a whole word that's a decimal number from 0 to max, or -1 */
static int
number(char *s, int max)
{
	int v;

	if(*s == 0)
		return -1;
	for(v = 0; *s >= '0' && *s <= '9'; s++)
		if((v = v*10 + (*s - '0')) > max)
			return -1;
	return *s == 0 ? v : -1;
}

/* a command written to audioctl; ctll is held */
static void
audioctl(void *arg, int nf, char **f, char *line)
{
	char *e;
	int i, v;

	USED(arg);
	if(nf != 2)
		errorf("unknown control message: %s", line);
	if(strcmp(f[0], "rate") == 0){
		v = number(f[1], 1000000);
		for(i = 0; i < Naudiorates; i++)
			if((audio->rates & 1<<i) && audiorates[i] == v)
				break;
		if(i == Naudiorates)
			errorf("no such rate: %s", f[1]);
		if(v != rate && playing)
			error(Einuse);
		rate = v;
	}else if(strcmp(f[0], "volume") == 0){
		if((v = number(f[1], 100)) < 0)
			errorf("bad volume: %s", f[1]);
		if((e = audio->volume(audio, v)) != nil)
			error(e);
		volume = v;
	}else if(strcmp(f[0], "out") == 0){
		for(i = 0; i < Maxaudioouts && audio->outs[i] != nil; i++)
			if(strcmp(audio->outs[i], f[1]) == 0)
				break;
		if(i == Maxaudioouts || audio->outs[i] == nil)
			errorf("no such output: %s", f[1]);
		if((e = audio->setout(audio, i)) != nil)
			error(e);
		audio->out = i;
	}else
		errorf("unknown control message: %s", line);
}

static long
audiowrite(Chan *c, void *buf, long n, vlong off)
{
	USED(off);
	switch((int)c->qid.path){
	case Qaudio:
		qlock(&wl);
		if(waserror()){
			qunlock(&wl);
			nexterror();
		}
		n = play(buf, n);
		poperror();
		qunlock(&wl);
		return n;
	case Qaudioctl:
		qlock(&ctll);
		if(waserror()){
			qunlock(&ctll);
			nexterror();
		}
		ctlwrite(c, buf, n, audioctl, nil);
		poperror();
		qunlock(&ctll);
		return n;
	}
	error(Eperm);
}

/* the driver's ring is silent, and it has chosen an output; -1 if there's a device already */
int
audioadd(Audio *a)
{
	char *e;
	int i;

	if(audio != nil || a->rates == 0)
		return -1;
	memset(a->ring, 0, a->nfrag * a->frag);
	/* 44,100 if it has it, else 48,000, else its first */
	for(i = 0; i < Naudiorates && audiorates[i] != rate; i++)
		;
	if((a->rates & 1<<i) == 0){
		for(i = 0; i < Naudiorates && audiorates[i] != 48000; i++)
			;
		if((a->rates & 1<<i) == 0)
			for(i = 0; (a->rates & 1<<i) == 0; i++)
				;
		rate = audiorates[i];
	}
	if((e = a->setout(a, a->out)) != nil || (e = a->volume(a, volume)) != nil){
		print("torch: audio %s: %s\n", a->name, e);
		return -1;
	}
	audio = a;
	return 0;
}

Dev audiodevtab = {
	.dc = 'A',
	.name = "audio",
	.attach = audioattach,
	.walk = audiowalk,
	.stat = audiostat,
	.open = audioopen,
	.create = devcreate,
	.close = audioclose,
	.read = audioread,
	.write = audiowrite,
	.remove = devremove,
	.wstat = devwstat,
};
