#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "io.h"
#include "fns.h"

/*
 * The PC's keyboard controller (an Intel 8042 in the PC AT, a corner of
 * the chipset or a laptop's embedded controller since) and the two PS/2
 * devices behind it: the keyboard on its first port (ISA interrupt 1) and
 * a mouse, or a laptop's touchpad pretending to be one, on its second
 * (interrupt 12).
 *
 * The controller's commands and its configuration byte are as IBM's PS/2
 * Hardware Interface Technical Reference describes them ("Keyboard and
 * Auxiliary Device Controller"); the devices' commands and the mouse's
 * three-byte packets are from the same reference's keyboard and mouse
 * chapters.
 *
 * The controller is left translating the keyboard's scan codes to set 1,
 * as it has since the AT: those are the key numbers port/kbd.c takes.
 *
 * Nothing here waits for ever: laptops' controllers are not all careful,
 * and a machine with a USB keyboard may have no 8042 at all.
 */

enum {
	Data	= 0x60,
	Status	= 0x64,		/* read */
	Cmd	= 0x64,		/* write */

	/* status */
	Outfull	= 1<<0,		/* a byte is waiting at Data */
	Infull	= 1<<1,		/* the controller hasn't taken the last byte written */
	Auxdata	= 1<<5,		/* the byte waiting came from the second port */

	/* controller commands */
	Rdconf	= 0x20,
	Wrconf	= 0x60,
	Auxoff	= 0xa7,
	Auxon	= 0xa8,
	Auxtest	= 0xa9,
	Selftest = 0xaa,
	Kbdtest	= 0xab,
	Kbdoff	= 0xad,
	Kbdon	= 0xae,
	Toaux	= 0xd4,		/* the next byte written to Data goes to the second port's device */

	/* the configuration byte */
	Kbdintr	= 1<<0,
	Auxintr	= 1<<1,
	Kbdclkoff = 1<<4,
	Auxclkoff = 1<<5,
	Xlate	= 1<<6,		/* translate the keyboard's scan codes to set 1 */

	/* device commands and answers */
	Devreset = 0xff,
	Devenable = 0xf4,	/* a keyboard: scan; a mouse: report */
	Devdefaults = 0xf6,
	Devrate	= 0xf3,		/* a mouse: so many reports a second, the next byte */
	Devid	= 0xf2,		/* what it is: 0 a mouse of three-byte packets, 3 one with a wheel */
	Wheelid	= 3,
	Ack	= 0xfa,
	Passed	= 0xaa,		/* a device's self-test after a reset; a mouse then sends its id, 0 */
	Selfok	= 0x55,		/* the controller's own */

	/* a mouse packet's first byte */
	Mleft	= 1<<0,
	Mright	= 1<<1,
	Mmiddle	= 1<<2,
	Msync	= 1<<3,		/* always set: how the start of a packet is told from its middle */
	Mxneg	= 1<<4,
	Myneg	= 1<<5,

	Wait	= 100,		/* milliseconds the controller gets to take a byte or give one */
	Resetwait = 1000,	/* and a device to test itself after a reset */

	Kbdirq	= 1,
	Auxirq	= 12,
};

static struct {
	int	e0;		/* the keyboard sent 0xE0: the next code is one of the added keys */
	int	skip;		/* bytes of Pause's sequence still to drop */
	uchar	pkt[4];		/* the mouse packet so far */
	int	npkt;
	int	wheel;		/* packets have a fourth byte: the wheel */
} s;

/* wait for the controller to take what was written; 0 if it never does */
static int
outready(void)
{
	u64 t0;

	t0 = archns();
	do{
		if(!(inb(Status) & Infull))
			return 1;
		pause();
	}while(archns() - t0 < Wait * 1000000ULL);
	return 0;
}

/* the next byte from the controller or a device, or -1 if none comes in ms milliseconds */
static int
getwait(int ms)
{
	u64 t0;

	t0 = archns();
	do{
		if(inb(Status) & Outfull)
			return inb(Data);
		pause();
	}while(archns() - t0 < ms * 1000000ULL);
	return -1;
}

static int
get(void)
{
	return getwait(Wait);
}

static void
flush(void)
{
	for(int i = 0; i < 64 && (inb(Status) & Outfull); i++)
		inb(Data);
}

static int
cmd(int c)
{
	if(!outready())
		return -1;
	outb(Cmd, c);
	return outready() ? 0 : -1;
}

static int
put(int b)
{
	if(!outready())
		return -1;
	outb(Data, b);
	return 0;
}

/* a command to a device, which answers Ack; on the second port if aux */
static int
devcmd(int aux, int b)
{
	if(aux && cmd(Toaux) < 0)
		return -1;
	if(put(b) < 0)
		return -1;
	/* a few tries: a byte the device was already sending may come first */
	for(int i = 0; i < 4; i++)
		switch(get()){
		case Ack:
			return 0;
		case -1:
			return -1;
		}
	return -1;
}

static int
mousereset(void)
{
	return devcmd(1, Devreset) == 0 && getwait(Resetwait) == Passed && get() == 0;
}

static int
mouserate(int n)
{
	return devcmd(1, Devrate) == 0 && devcmd(1, n) == 0;
}

/*
 * A mouse with a wheel sends packets of three bytes like any other until
 * it's asked for reports at these three rates in turn, when its id becomes
 * 3 and its packets have a fourth byte (Microsoft's IntelliMouse, which
 * every wheel since follows). Defaults, set after, don't undo it.
 */
static int
haswheel(void)
{
	return mouserate(200) && mouserate(100) && mouserate(80) && devcmd(1, Devid) == 0 && get() == Wheelid;
}

static void
kbdbyte(int b)
{
	int key;

	if(s.skip > 0){
		s.skip--;
		return;
	}
	switch(b){
	case 0xe0:
		s.e0 = 1;
		return;
	case 0xe1:		/* Pause, the one key with a six-byte code and no release: E1 1D 45 E1 9D C5 */
		s.skip = 2;
		return;
	case 0x00: case 0xff:	/* the keyboard's own errors */
	case Ack:
		return;
	}
	key = (b & 0x7f) | (s.e0 ? 0x80 : 0);
	s.e0 = 0;
	kbdkey(key, !(b & 0x80));
}

static void
mousebyte(int b)
{
	int dx, dy, buttons, z;

	if(s.npkt == 0 && !(b & Msync))
		return;		/* not a packet's first byte: wait for one */
	s.pkt[s.npkt++] = b;
	if(s.npkt < (s.wheel ? 4 : 3))
		return;
	s.npkt = 0;
	/* nine-bit two's complement: the sign bits are in the first byte. Up is positive, unlike the screen */
	dx = s.pkt[1] - (s.pkt[0] & Mxneg ? 256 : 0);
	dy = s.pkt[2] - (s.pkt[0] & Myneg ? 256 : 0);
	buttons = (s.pkt[0] & Mleft ? 1 : 0) | (s.pkt[0] & Mmiddle ? 2 : 0) | (s.pkt[0] & Mright ? 4 : 0);
	mousetrack(dx, -dy, buttons);
	if(s.wheel){
		/* four bits, two's complement; towards the user is positive */
		z = (s.pkt[3] & 0xf) >= 8 ? (s.pkt[3] & 0xf) - 16 : s.pkt[3] & 0xf;
		if(z != 0)
			mousewheel(-z);
	}
}

/* both ports' interrupts come here: the status says whose byte it is */
static void
i8042intr(Ureg *u, void *arg)
{
	int st, b;

	USED(u);
	USED(arg);
	for(int i = 0; i < 32; i++){
		st = inb(Status);
		if(!(st & Outfull))
			break;
		b = inb(Data);
		if(st & Auxdata)
			mousebyte(b);
		else
			kbdbyte(b);
	}
}

void
i8042init(void)
{
	int conf, aux, kbd, r;

	/* no controller reads as all ones: an empty bus */
	if(inb(Status) == 0xff){
		print("torch: i8042: none\n");
		return;
	}
	/* both ports off while we talk to the controller, and anything a key press left behind dropped */
	cmd(Kbdoff);
	cmd(Auxoff);
	flush();
	if(cmd(Rdconf) < 0 || (conf = get()) < 0){
		print("torch: i8042: no answer\n");
		return;
	}
	conf &= ~(Kbdintr | Auxintr);
	conf |= Xlate;
	cmd(Wrconf);
	put(conf);

	r = -1;
	if(cmd(Selftest) == 0)
		r = get();
	if(r != Selfok)
		print("torch: i8042: self-test said %#x, going on\n", r);
	/* the self-test resets some controllers: the configuration again */
	cmd(Wrconf);
	put(conf);

	/* a second port exists if switching it on clears its "clock off" bit */
	aux = 0;
	if(cmd(Auxon) == 0 && cmd(Rdconf) == 0 && (r = get()) >= 0 && !(r & Auxclkoff))
		aux = cmd(Auxtest) == 0 && get() == 0;
	cmd(Auxoff);
	/* some laptops' controllers answer this test wrongly and have a keyboard all the same: say so and go on */
	kbd = 1;
	if(cmd(Kbdtest) < 0 || (r = get()) != 0)
		print("torch: i8042: the keyboard port's test said %#x, going on\n", r);
	flush();

	if(kbd){
		cmd(Kbdon);
		/*
		 * The keyboard is not reset: the firmware has done that, a
		 * laptop's embedded controller may take it badly, and
		 * VirtualBox's keyboard acknowledges a reset and then never
		 * reports its self-test. Asking it to scan is enough.
		 */
		if(devcmd(0, Devenable) < 0)
			print("torch: i8042: no keyboard answered; one may be plugged in later\n");
	}
	if(aux){
		/* with the keyboard held back, so that a key isn't taken for the mouse's answer */
		cmd(Kbdoff);
		cmd(Auxon);
		aux = mousereset();
		if(aux){
			s.wheel = haswheel();
			if(!s.wheel)
				aux = mousereset();	/* it may have been taken half way: from the start, with no wheel */
			aux = aux && devcmd(1, Devdefaults) == 0 && devcmd(1, Devenable) == 0;
		}
		if(!aux)
			cmd(Auxoff);
		if(kbd)
			cmd(Kbdon);
	}
	flush();

	/* interrupts: routed first, then allowed (the lines are edge triggered: see uartintr) */
	conf &= ~(Kbdclkoff | Auxclkoff);
	if(kbd && intrenable(Kbdirq, i8042intr, nil, "kbd") == 0)
		conf |= Kbdintr;
	if(aux && intrenable(Auxirq, i8042intr, nil, "mouse") == 0)
		conf |= Auxintr;
	else
		conf |= Auxclkoff;
	if(!(conf & Kbdintr))
		conf |= Kbdclkoff;	/* a port nobody listens to must not fill the buffer the other shares */
	cmd(Wrconf);
	put(conf);
	/* a byte that came in before interrupts were allowed raised no edge, and would block every later one: take it now */
	i8042intr(nil, nil);
	print("torch: i8042:%s%s\n", kbd ? " keyboard" : "", aux ? " mouse" : kbd ? "" : " nothing on it");
}
