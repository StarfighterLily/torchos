#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "io.h"
#include "fns.h"

/*
 * The PC's serial ports, 16550s: COM1 (I/O port 0x3F8, ISA interrupt 4),
 * which the console is on, and COM2 (0x2F8, interrupt 3); eia0 and eia1
 * (port/devuart.c). COM3 and COM4 share those interrupts, which on a line
 * that's edge triggered two ports can't safely do, and are left alone.
 *
 * COM1 is 115200 baud, 8 bits, no parity. The console's output is polled, so
 * the kernel can print with interrupts off; its input, and both ways of the
 * other port, go by interrupt.
 * Register names and bits are the 16550 data sheet's (National
 * Semiconductor PC16550D).
 * Laptops rarely have one, so each is probed first; and a port that never
 * becomes ready is given up on, so a missing or stuck UART can't hang boot.
 */

enum {
	Data	= 0,	/* receive/transmit; divisor low when Dlab is set */
	Ier	= 1,	/* interrupt enable; divisor high when Dlab is set */
	Iir	= 2,	/* read: which interrupt */
	Fcr	= 2,	/* written: FIFO control */
	Lcr	= 3,	/* line control */
	Mcr	= 4,	/* modem control */
	Lsr	= 5,	/* line status */
	Msr	= 6,	/* modem status */
	Scratch	= 7,

	Erda	= 0x01,		/* Ier: interrupt when a byte has come */
	Ethre	= 0x02,		/* Ier: when there's room to send; at once, if there is as it's set */
	Nopend	= 0x01,		/* Iir: no interrupt is pending */
	Fifos	= 0xc0,		/* Iir: both set, there are FIFOs, and they work */
	Nfifo	= 16,
	L5	= 0x00,		/* Lcr: 5 data bits; 6, 7 and 8 are 1, 2 and 3 */
	L2stop	= 0x04,
	Lpar	= 0x08,
	Leven	= 0x10,
	Dlab	= 0x80,		/* Lcr: the divisor is visible at Data and Ier */
	Dtr	= 0x01,		/* Mcr */
	Rts	= 0x02,
	Out2	= 0x08,		/* Mcr: on a PC, the gate between the UART's interrupt and the interrupt line */
	Dr	= 0x01,		/* Lsr: a received byte is waiting */
	Oe	= 0x02,		/* Lsr: one was lost before it; then what's wrong with this one */
	Pe	= 0x04,
	Fe	= 0x08,
	Bi	= 0x10,		/* a break, which comes as a zero byte */
	Thre	= 0x20,		/* Lsr: the transmit register, or FIFO, is empty */

	Clock	= 115200,	/* the divisor divides this */
	Spins	= 100000,	/* how long to wait for Thre before giving up on a byte */
	Turns	= 64,		/* an interrupt's most: one that has gone away reads as all ones, for ever */
};

typedef struct Com Com;
struct Com {
	Uart	u;
	int	port;
	int	irq;
	Lock	regs;		/* Data and Ier, which are the divisor while it's being set; nothing else is taken with it */
	int	present;
	int	depth;		/* what the transmitter takes at once */
	u8	ier;
};

static Com coms[] = {
	{.port = 0x3f8, .irq = 4, .u = {.n = 0, .console = 1}},
	{.port = 0x2f8, .irq = 3, .u = {.n = 1}},
};

static void
uartputc(int c)
{
	int port;

	port = coms[0].port;
	for(int i = 0; i < Spins && !(inb(port+Lsr) & Thre); i++)
		pause();
	outb(port+Data, c);
	coms[0].u.out++;
}

static void
uartputs(char *s, int n)
{
	for(int i = 0; i < n; i++){
		if(s[i] == '\n')
			uartputc('\r');
		uartputc(s[i]);
	}
}

/* a divisor within 3% of what's asked, which a receiver allows */
static int
setfmt(Uart *u, Uartfmt *f)
{
	int div, is, port;
	u8 lcr;

	port = ((Com*)u)->port;
	div = (Clock + f->baud/2) / f->baud;
	if(div < 1 || div > 0xffff)
		return -1;
	is = Clock / div;
	if((is > f->baud ? is - f->baud : f->baud - is) > f->baud/32)
		return -1;
	lcr = L5 + (f->bits - 5);
	if(f->stop == 2)
		lcr |= L2stop;
	if(f->parity != 'n')
		lcr |= Lpar | (f->parity == 'e' ? Leven : 0);
	ilock(&((Com*)u)->regs);
	outb(port+Lcr, Dlab);
	outb(port+Data, div & 0xff);
	outb(port+Ier, div >> 8);
	outb(port+Lcr, lcr);
	iunlock(&((Com*)u)->regs);
	return 0;
}

static void
start(Uart *u)
{
	Com *c;

	c = (Com*)u;
	if(c->ier & Ethre)
		return;
	c->ier |= Ethre;
	outb(c->port+Ier, c->ier);
}

static void
signals(Uart *u, char *buf, int n)
{
	static char *names[4] = {" cts", " dsr", " ring", " carrier"};	/* Msr's top four bits */
	int k, msr;

	msr = inb(((Com*)u)->port+Msr) >> 4;
	k = 0;
	buf[0] = 0;
	for(int i = 0; i < 4; i++)
		if(msr & 1<<i)
			k += snprint(buf + k, n - k, "%s", names[i]);
}

/* a real 16550 gives back what's written to its scratch register */
static int
probe(Com *c)
{
	static Uartfmt first = {115200, 8, 'n', 1};

	outb(c->port+Scratch, 0x5a);
	if(inb(c->port+Scratch) != 0x5a)
		return 0;
	outb(c->port+Scratch, 0xa5);
	if(inb(c->port+Scratch) != 0xa5)
		return 0;

	outb(c->port+Lcr, 0);
	outb(c->port+Ier, 0);			/* no interrupts yet */
	c->u.fmt = first;
	c->u.set = setfmt;
	c->u.start = start;
	c->u.signals = signals;
	setfmt(&c->u, &first);
	outb(c->port+Fcr, 0x07);		/* FIFOs on and cleared */
	c->depth = (inb(c->port+Iir) & Fifos) == Fifos ? Nfifo : 1;
	outb(c->port+Mcr, Dtr|Rts);
	c->present = 1;
	return 1;
}

void
uartinit(void)
{
	if(probe(&coms[0]))
		consadd(uartputs);
}

int
uartkey(void)
{
	if(!coms[0].present || (inb(coms[0].port+Lsr) & Dr) == 0)
		return 0;
	inb(coms[0].port+Data);
	return 1;
}

/* the line's status, and the byte that goes with it if there is one */
static int
status(Com *c, int *b)
{
	int lsr;

	ilock(&c->regs);
	lsr = inb(c->port+Lsr);
	if(lsr & Dr)
		*b = inb(c->port+Data);
	iunlock(&c->regs);
	return lsr;
}

/*
 * What has come, and the line status after: reading it forgets what was
 * wrong, so it's read once. The turns are counted before the look, since
 * that takes the byte too: one taken after the last turn would be lost.
 */
static int
receive(Com *c)
{
	int b, lsr;

	lsr = 0;
	for(int i = 0; i < Turns && ((lsr = status(c, &b)) & (Dr|Oe)); i++){
		if(lsr & Oe)
			c->u.overrun++;
		if(!(lsr & Dr))
			continue;
		if(lsr & Bi){
			c->u.breaks++;
			continue;
		}
		if(lsr & Fe)
			c->u.framing++;
		if(lsr & Pe)
			c->u.parity++;
		uartin(&c->u, b);
	}
	return lsr;
}

static void
transmit(Com *c, int lsr)
{
	int b;

	ilock(&c->u.l);
	if((c->ier & Ethre) && (lsr & Thre)){
		for(int i = 0; i < c->depth; i++){
			if((b = uartout(&c->u)) < 0){
				c->ier &= ~Ethre;
				outb(c->port+Ier, c->ier);
				break;
			}
			outb(c->port+Data, b);
		}
	}
	iunlock(&c->u.l);
}

/*
 * The line is edge triggered: it rises again only once the UART has let it
 * fall, so every interrupt there is is dealt with before this returns.
 */
static void
uartintr1(Ureg *u, void *arg)
{
	Com *c;
	int lsr;

	USED(u);
	c = arg;
	for(int i = 0; i < Turns && !(inb(c->port+Iir) & Nopend); i++){
		lsr = receive(c);
		if(!c->u.console)
			transmit(c, lsr);
		inb(c->port+Msr);
	}
}

/*
 * Take input, once there are interrupts. The order matters here too: route
 * the line, empty the receiver, and only then let the UART raise it, or a
 * byte already waiting would hold the line up for ever with nobody having
 * seen it rise.
 */
static void
enable(Com *c)
{
	if(intrenable(c->irq, uartintr1, c, "uart") < 0){
		print("torch: eia%d: no interrupt\n", c->u.n);
		return;
	}
	for(int i = 0; i < Turns && (inb(c->port+Lsr) & Dr); i++)
		inb(c->port+Data);
	outb(c->port+Mcr, Dtr|Rts|Out2);
	c->ier = Erda;
	outb(c->port+Ier, c->ier);
	uartadd(&c->u);
	print("torch: eia%d: 16550 at %#x irq %d%s\n", c->u.n, c->port, c->irq, c->u.console ? ", the console's" : "");
}

void
uartintr(void)
{
	if(coms[0].present)
		enable(&coms[0]);
	for(int i = 1; i < (int)nelem(coms); i++)
		if(probe(&coms[i]))
			enable(&coms[i]);
}
