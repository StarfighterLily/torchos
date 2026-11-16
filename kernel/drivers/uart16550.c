#include "u.h"
#include "lib.h"
#include "port.h"
#include "io.h"

/*
 * The PC's first serial port (COM1, a 16550 at I/O port 0x3F8), output
 * only so far: 115200 baud, 8 bits, no parity, polled.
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

	Spins	= 100000,	/* how long to wait for Thre before giving up on a byte */
};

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
	consadd(uartputs);
}
