#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "fns.h"

/*
 * The PL011 UART (ARM DDI 0183, "PrimeCell UART (PL011) Technical
 * Reference Manual"), the serial lines of QEMU's virt machine and many
 * others. The console's is the one the device tree's /chosen stdout-path
 * names, or the first there is; it's eia0, and any others eia1 and on, in
 * the tree's order (port/devuart.c). Firmware has set the console's speed;
 * its output is polled, so the kernel can print with interrupts off, and its
 * input, and both ways of the others, go by interrupt, as on the PC
 * (drivers/uart16550.c).
 *
 * The console's is found and mapped before there's memory (earlymap), so the
 * first line of the boot can be printed.
 */

enum {
	Dr	= 0x000,	/* data, with what's wrong with a byte in the bits above it */
	Fr	= 0x018,	/* flags */
	Ibrd	= 0x024,	/* the divisor: whole, and sixty-fourths */
	Fbrd	= 0x028,
	Lcrh	= 0x02c,	/* line control; a write takes the divisor too */
	Cr	= 0x030,	/* control */
	Imsc	= 0x038,	/* interrupt mask: set is on */
	Icr	= 0x044,	/* interrupt clear */

	Fe	= 1<<8,		/* Dr: framing, parity, a break, and one lost before it */
	Pe	= 1<<9,
	Be	= 1<<10,
	Oe	= 1<<11,
	Cts	= 1<<0,		/* Fr */
	Dsr	= 1<<1,
	Dcd	= 1<<2,
	Busy	= 1<<3,		/* Fr: still sending */
	Rxfe	= 1<<4,		/* Fr: the receive FIFO is empty */
	Txff	= 1<<5,		/* Fr: the transmit FIFO is full */
	Rxim	= 1<<4,		/* Imsc: received */
	Txim	= 1<<5,		/* Imsc: the transmit FIFO has drained past its mark */
	Rtim	= 1<<6,		/* Imsc: receive timeout, a byte or more waiting for a while */
	Uarten	= 1<<0,		/* Cr */
	Txe	= 1<<8,
	Rxe	= 1<<9,
	Dtr	= 1<<10,
	Rts	= 1<<11,
	Pen	= 1<<1,		/* Lcrh: parity */
	Eps	= 1<<2,		/* even */
	Stp2	= 1<<3,
	Fen	= 1<<4,		/* FIFOs on */
	Wlenshift = 5,		/* 0 is 5 bits, to 3, 8 */
	Wlen8	= 3<<Wlenshift,

	Nline	= 4,
	Spins	= 100000,
	Turns	= 64,
};

typedef struct Line Line;
struct Line {
	Uart	u;
	uchar	*regs;
	int	node;
	u32	clock;		/* what the divisor divides; 0 if the tree doesn't say */
};

static Line lines[Nline];	/* the console's first */
static int nline;

static u32
rd(Line *l, int off)
{
	return *(volatile u32*)(l->regs + off);
}

static void
wr(Line *l, int off, u32 v)
{
	*(volatile u32*)(l->regs + off) = v;
}

static void
uartputc(int c)
{
	for(int i = 0; i < Spins && (rd(&lines[0], Fr) & Txff); i++)
		archpause();
	wr(&lines[0], Dr, c);
	lines[0].u.out++;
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

/* the line control, and the divisor if it isn't 0: they change only with the UART off and done sending (3.3.7) */
static void
setline(Line *l, u32 div, u32 lcrh)
{
	u32 cr;

	for(int i = 0; i < Spins && (rd(l, Fr) & Busy); i++)
		archpause();
	cr = rd(l, Cr);
	wr(l, Cr, 0);
	if(div != 0){
		wr(l, Ibrd, div >> 6);
		wr(l, Fbrd, div & 63);
	}
	wr(l, Lcrh, lcrh);
	wr(l, Cr, cr);
}

/* a speed within 3% of what's asked, which a receiver allows */
static int
setfmt(Uart *u, Uartfmt *f)
{
	Line *l;
	u32 lcrh;
	u64 div, is;

	l = (Line*)u;
	div = 0;
	if(f->baud != u->fmt.baud){
		if(l->clock == 0)
			return -1;
		div = ((u64)l->clock*4 + f->baud/2) / f->baud;	/* clock/(16*baud), in sixty-fourths (3.3.6) */
		if(div < 64 || div > 0xffff<<6)
			return -1;
		is = (u64)l->clock*4 / div;
		if((is > (u64)f->baud ? is - f->baud : f->baud - is) > (u64)f->baud/32)
			return -1;
	}
	lcrh = Fen | (f->bits - 5)<<Wlenshift;
	if(f->stop == 2)
		lcrh |= Stp2;
	if(f->parity != 'n')
		lcrh |= Pen | (f->parity == 'e' ? Eps : 0);
	setline(l, div, lcrh);
	return 0;
}

/*
 * The transmit interrupt comes as the FIFO drains past its mark, never for
 * one that's empty already: so the FIFO is filled here, and the interrupt
 * asked for only if that left something over, when it's sure to come.
 */
static void
start(Uart *u)
{
	Line *l;
	int b;

	l = (Line*)u;
	b = 0;
	while(!(rd(l, Fr) & Txff) && (b = uartout(u)) >= 0)
		wr(l, Dr, b);
	wr(l, Imsc, Rxim | Rtim | (b >= 0 ? Txim : 0));
}

static void
signals(Uart *u, char *buf, int n)
{
	u32 fr;

	fr = rd((Line*)u, Fr);
	snprint(buf, n, "%s%s%s", fr & Cts ? " cts" : "", fr & Dsr ? " dsr" : "", fr & Dcd ? " carrier" : "");
}

/* the speed firmware left, if it can be told */
static int
speed(Line *l)
{
	u32 div;

	div = (rd(l, Ibrd) & 0xffff)<<6 | (rd(l, Fbrd) & 63);
	return l->clock != 0 && div >= 64 ? ((u64)l->clock*4 + div/2) / div : 0;
}

/* node's line, if it's one that can be used: the next of lines */
static Line*
found(int node)
{
	static Uartfmt first = {0, 8, 'n', 1};
	u64 pa, size;
	u32 *clocks;
	char *status;
	Line *l;
	int len, n;

	status = dtstr(node, "status");
	if(nline == Nline || (status != nil && strcmp(status, "okay") != 0 && strcmp(status, "ok") != 0))
		return nil;
	l = &lines[nline];
	if(dtreg(node, 0, &pa, &size) < 0 || (l->regs = earlymap(pa, PGSIZE)) == nil)
		return nil;
	l->node = node;
	clocks = dtprop(node, "clocks", &len);	/* the UART's own first (the binding, arm,pl011) */
	if(clocks != nil && len >= 4 && (n = dtphandle(be32(clocks))) >= 0)
		l->clock = dtpropu32(n, "clock-frequency", 0);
	l->u.n = nline;
	l->u.fmt = first;
	l->u.fmt.baud = speed(l);
	l->u.start = start;
	l->u.set = setfmt;
	l->u.signals = signals;
	nline++;
	return l;
}

void
uartinit(void)
{
	Line *l;
	int node;

	node = stdoutnode();
	if(node < 0)
		node = dtfind("arm,pl011", -1);
	if(node < 0 || (l = found(node)) == nil)
		return;
	l->u.console = 1;
	/* firmware may have left the FIFOs off (none at all, booted as Linux) */
	if((rd(l, Lcrh) & (Fen|Wlen8)) != (Fen|Wlen8))
		setline(l, 0, Fen | Wlen8);
	wr(l, Cr, rd(l, Cr) | Uarten | Txe | Rxe);
	consadd(uartputs);
}

int
uartkey(void)
{
	if(nline == 0 || (rd(&lines[0], Fr) & Rxfe))
		return 0;
	rd(&lines[0], Dr);
	return 1;
}

static void
uartrx(Ureg *u, void *arg)
{
	Line *l;
	u32 d;

	USED(u);
	l = arg;
	/*
	 * The receive interrupt goes as the FIFO is read down (DDI 0183,
	 * 3.4.4), and isn't cleared here: cleared, it wouldn't come again for
	 * what's still there, since QEMU's comes only as the FIFO stops
	 * being empty. The timeout's must be cleared, first, so a byte after
	 * the last look raises it again; and the transmitter's, before the FIFO
	 * is filled, so that its draining raises it again.
	 */
	wr(l, Icr, Rtim | Txim);
	for(int i = 0; i < Turns && !(rd(l, Fr) & Rxfe); i++){
		d = rd(l, Dr);
		if(d & Oe)
			l->u.overrun++;
		if(d & Be){
			l->u.breaks++;
			continue;
		}
		if(d & Fe)
			l->u.framing++;
		if(d & Pe)
			l->u.parity++;
		uartin(&l->u, d & 0xff);
	}
	if(!l->u.console){
		ilock(&l->u.l);
		start(&l->u);
		iunlock(&l->u.l);
	}
}

static void
enable(Line *l)
{
	int id, level;

	if((id = dtintr(l->node, 0, &level)) < 0 || vectorenable(id, uartrx, l, "uart") < 0 || gicenable(id, level, 0) < 0){
		print("torch: eia%d: no interrupt\n", l->u.n);
		return;
	}
	wr(l, Icr, 0x7ff);
	wr(l, Imsc, Rxim | Rtim);
	uartadd(&l->u);
	print("torch: eia%d: pl011 irq %d%s\n", l->u.n, id, l->u.console ? ", the console's" : "");
}

void
uartintr(void)
{
	static Uartfmt fmt = {115200, 8, 'n', 1};
	Line *l;

	if(nline > 0)
		enable(&lines[0]);
	else
		nline = 1;		/* eia0 is the console's, if only it had one */
	for(int n = dtfind("arm,pl011", -1); n >= 0; n = dtfind("arm,pl011", n)){
		if(n == lines[0].node || (l = found(n)) == nil)
			continue;
		/* nobody has used it: 115200 if that can be set, else whatever it is */
		wr(l, Cr, 0);
		if(l->u.fmt.baud != fmt.baud && setfmt(&l->u, &fmt) == 0)
			l->u.fmt = fmt;
		else
			setline(l, 0, Fen | Wlen8);
		wr(l, Cr, Uarten | Txe | Rxe | Dtr | Rts);
		enable(l);
	}
}
