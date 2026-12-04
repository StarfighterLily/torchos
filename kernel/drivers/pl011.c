#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "fns.h"

/*
 * The PL011 UART (ARM DDI 0183, "PrimeCell UART (PL011) Technical
 * Reference Manual"), the console's serial line on QEMU's virt machine and
 * many others: the one the device tree's /chosen stdout-path names, or the
 * first there is. Firmware has set its speed; output is polled, so the
 * kernel can print with interrupts off, and input interrupts and goes to
 * the line discipline as on the PC (drivers/uart16550.c).
 *
 * It's found and mapped before there's memory (earlymap), so the first
 * line of the boot can be printed.
 */

enum {
	Dr	= 0x000,	/* data */
	Fr	= 0x018,	/* flags */
	Imsc	= 0x038,	/* interrupt mask: set is on */
	Mis	= 0x040,	/* interrupts that are on and asserted */
	Icr	= 0x044,	/* interrupt clear */
	Cr	= 0x030,	/* control */
	Lcrh	= 0x02c,	/* line control */

	Txff	= 1<<5,		/* Fr: the transmit FIFO is full */
	Rxfe	= 1<<4,		/* Fr: the receive FIFO is empty */
	Rxim	= 1<<4,		/* Imsc: received */
	Rtim	= 1<<6,		/* Imsc: receive timeout, a byte or more waiting for a while */
	Uarten	= 1<<0,		/* Cr */
	Txe	= 1<<8,
	Rxe	= 1<<9,
	Busy	= 1<<3,		/* Fr: still sending */
	Fen	= 1<<4,		/* Lcrh: FIFOs on */
	Wlen8	= 3<<5,		/* Lcrh: 8 bits */

	Spins	= 100000,
};

static uchar *regs;
static int node = -1;

static u32
rd(int off)
{
	return *(volatile u32*)(regs + off);
}

static void
wr(int off, u32 v)
{
	*(volatile u32*)(regs + off) = v;
}

static void
uartputc(int c)
{
	for(int i = 0; i < Spins && (rd(Fr) & Txff); i++)
		archpause();
	wr(Dr, c);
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

/* the node /chosen's stdout-path names ("/pl011@9000000", maybe with ":115200" after), if it's a PL011 */
static int
stdoutnode(void)
{
	char path[128], *p;
	int n, len;

	p = dtprop(dtpath("/chosen"), "stdout-path", &len);
	if(p == nil || len >= (int)sizeof path)
		return -1;
	memmove(path, p, len);
	path[len] = 0;
	if((p = strchr(path, ':')) != nil)
		*p = 0;
	n = dtpath(path);
	return n >= 0 && dtcompatible(n, "arm,pl011") ? n : -1;
}

void
uartinit(void)
{
	u64 pa, size;

	node = stdoutnode();
	if(node < 0)
		node = dtfind("arm,pl011", -1);
	if(node < 0 || dtreg(node, 0, &pa, &size) < 0)
		return;
	regs = earlymap(pa, PGSIZE);
	if(regs == nil)
		return;
	/*
	 * Firmware may have left the FIFOs off (none at all, booted as
	 * Linux): Lcrh changes only with the UART off and done sending.
	 */
	if((rd(Lcrh) & (Fen|Wlen8)) != (Fen|Wlen8)){
		for(int i = 0; i < Spins && (rd(Fr) & Busy); i++)
			archpause();
		wr(Cr, 0);
		wr(Lcrh, Fen | Wlen8);
	}
	wr(Cr, rd(Cr) | Uarten | Txe | Rxe);
	consadd(uartputs);
}

int
uartkey(void)
{
	if(regs == nil || (rd(Fr) & Rxfe))
		return 0;
	rd(Dr);
	return 1;
}

static void
uartrx(Ureg *u, void *arg)
{
	USED(u);
	USED(arg);
	/*
	 * The receive interrupt goes as the FIFO is read down (DDI 0183,
	 * 3.4.4), and isn't cleared here: cleared, it wouldn't come again for
	 * what's still there, since QEMU's comes only as the FIFO stops
	 * being empty. The timeout's must be cleared, first, so a byte after
	 * the last look raises it again.
	 */
	wr(Icr, Rtim);
	for(int i = 0; i < 64 && !(rd(Fr) & Rxfe); i++)
		ttyserial(rd(Dr) & 0xff);
}

void
uartintr(void)
{
	int id, level;

	if(regs == nil || (id = dtintr(node, 0, &level)) < 0)
		return;
	if(vectorenable(id, uartrx, nil, "uart") < 0 || gicenable(id, level, 0) < 0)
		return;
	wr(Icr, 0x7ff);
	wr(Imsc, Rxim | Rtim);
}
