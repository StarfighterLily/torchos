#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "io.h"
#include "fns.h"

/*
 * The PC's first serial port (COM1, a 16550 at I/O port 0x3F8, ISA
 * interrupt 4): 115200 baud, 8 bits, no parity. Output is polled, so the
 * kernel can print with interrupts off; input interrupts, and goes to the
 * console's line discipline as a second keyboard.
 * Register names and bits are the 16550 data sheet's (National
 * Semiconductor PC16550D).
 * Laptops rarely have one, so it's probed first; and a port that never
 * becomes ready is given up on, so a missing or stuck UART can't hang boot.
 */

enum {
	Com1	= 0x3f8,

	Data	= 0,	/* receive/transmit; divisor low when Dlab is set */
	Ier	= 1,	/* interrupt enable; divisor high when Dlab is set */
	Fcr	= 2,	/* FIFO control */
	Lcr	= 3,	/* line control */
	Mcr	= 4,	/* modem control */
	Lsr	= 5,	/* line status */
	Scratch	= 7,

	Dlab	= 0x80,		/* Lcr: the divisor is visible at Data and Ier */
	L8n1	= 0x03,		/* Lcr: 8 data bits, no parity, 1 stop bit */
	Thre	= 0x20,		/* Lsr: the transmit register is empty */
	Dr	= 0x01,		/* Lsr: a received byte is waiting */
	Erda	= 0x01,		/* Ier: interrupt when one is */
	Out2	= 0x08,		/* Mcr: on a PC, the gate between the UART's interrupt and the interrupt line */
	Irq	= 4,

	Spins	= 100000,	/* how long to wait for Thre before giving up on a byte */
};

static int present;

static void
uartputc(int c)
{
	for(int i = 0; i < Spins && !(inb(Com1+Lsr) & Thre); i++)
		pause();
	outb(Com1+Data, c);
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

void
uartinit(void)
{
	/* a real 16550 gives back what's written to its scratch register */
	outb(Com1+Scratch, 0x5a);
	if(inb(Com1+Scratch) != 0x5a)
		return;
	outb(Com1+Scratch, 0xa5);
	if(inb(Com1+Scratch) != 0xa5)
		return;

	outb(Com1+Ier, 0);		/* no interrupts: polled */
	outb(Com1+Lcr, Dlab);
	outb(Com1+Data, 1);		/* divisor 1: 115200 baud */
	outb(Com1+Ier, 0);
	outb(Com1+Lcr, L8n1);
	outb(Com1+Fcr, 0x07);		/* FIFOs on and cleared */
	outb(Com1+Mcr, 0x03);		/* DTR and RTS */
	present = 1;
	consadd(uartputs);
}

int
uartkey(void)
{
	if(!present || (inb(Com1 + Lsr) & Dr) == 0)
		return 0;
	inb(Com1 + Data);
	return 1;
}

static void
uartrx(Ureg *u, void *arg)
{
	USED(u);
	USED(arg);
	/* bounded: a UART that has gone away reads as all ones, "a byte is waiting" for ever */
	for(int i = 0; i < 64 && (inb(Com1+Lsr) & Dr); i++)
		ttyserial(inb(Com1+Data));
}

/*
 * Take input, once there are interrupts. The line is edge triggered, so
 * the order matters: route it, empty the receiver, and only then let the
 * UART raise it, or a byte already waiting would hold the line up for ever
 * with nobody having seen it rise.
 */
void
uartintr(void)
{
	if(!present || intrenable(Irq, uartrx, nil, "uart") < 0)
		return;
	for(int i = 0; i < 64 && (inb(Com1+Lsr) & Dr); i++)
		inb(Com1+Data);
	outb(Com1+Mcr, 0x03 | Out2);
	outb(Com1+Ier, Erda);
}
