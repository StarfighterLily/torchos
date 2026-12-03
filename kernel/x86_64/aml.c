#include "uacpi.h"
#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"
#include "error.h"

/*
 * The rest of ACPI, which is programs: AML, in the firmware's DSDT and
 * SSDTs, run by uACPI (docs/platforms.md, "x86-64: ACPI tables and PCI").
 * Turning the machine off, the power button, the battery, the adapter, the
 * lid, the backlight, and which interrupt line each PCI device's pin is
 * wired to. Section numbers are the ACPI Specification 6.5's.
 *
 * acpi=off on the kernel's command line does without any of it.
 */

enum {
	/* the embedded controller (12.2, 12.3): its status, and commands */
	Ecobf	= 1<<0,		/* there's a byte to read */
	Ecibf	= 1<<1,		/* it hasn't taken the last one written */
	Ecsci	= 1<<5,		/* it has an event */
	Ecread	= 0x80,
	Ecwrite	= 0x81,
	Ecquery	= 0x84,
	Ecms	= 500,		/* it's given this long to do anything */
	Ecretry	= 1,		/* seconds it's let be, when it hasn't answered */
	Ecspinus = 100,		/* spun for, before sleeping between looks */
	Ecqueries = 32,		/* events taken at once */

	Maxbat	= 2,
	Maxlevel = 128,

	Batpresent = 1<<4,	/* _STA (6.3.7) */
	Batdis	= 1<<0,		/* _BST's state (10.2.2.11) */
	Batchg	= 1<<1,

	Notepower = 0x80,	/* a power button's Notify (4.8.3.2) */
};

#define Unknown	0xffffffffU	/* what _BIF and _BST say of what they don't know */

static int on;			/* uACPI is up, its namespace initialised */

static uacpi_namespace_node *bat[Maxbat], *ac, *lid, *lcd;
static int nbat;
static int level[Maxlevel], nlevel;	/* of the backlight's brightness */

static struct {
	uacpi_namespace_node *node;
	u16	data, cmd;	/* ports */
	int	nport;		/* found, in _CRS */
	QLock	lk;
	int	event;		/* it may have one */
	int	dead;		/* it timed out: not waited for at length again for a while, or till it answers */
	u64	diedat;
	u64	timeouts;
} ec;

static struct {
	int	pressed;	/* the power button has been */
} button;

static int
failed(char *what, uacpi_status s)
{
	if(s == UACPI_STATUS_OK)
		return 0;
	print("torch: acpi: %s: %s\n", what, uacpi_status_to_string(s));
	return 1;
}

static int
integer(uacpi_namespace_node *n, char *name, u64 *v)
{
	uacpi_u64 x;

	if(uacpi_eval_simple_integer(n, name, &x) != UACPI_STATUS_OK)
		return -1;
	*v = x;
	return 0;
}

/* element i of a package, if it's a number */
static u64
element(uacpi_object_array *a, usize i)
{
	uacpi_u64 v;

	if(i >= a->count || uacpi_object_get_integer(a->objects[i], &v) != UACPI_STATUS_OK)
		return Unknown;
	return v == ~(uacpi_u64)0 ? Unknown : v;	/* Ones, in a table of revision 2: 64 bits of it */
}

/*
 * The embedded controller: a slow little computer behind two ports, which
 * AML reads the battery through. A byte at a time: a command, an address,
 * the byte. Its interrupt is a GPE, which says only that its status changed.
 */
static int
ecwait(int bit, int want)
{
	u64 t, ns;
	int brief;

	t = archns();
	brief = ec.dead && t - ec.diedat < Ecretry * 1000000000ULL;
	while((inb(ec.cmd) & bit) != (want ? bit : 0)){
		ns = archns() - t;
		if(ns > Ecms * 1000000ULL || (brief && ns > Ecspinus * 1000ULL)){
			if(ec.timeouts++ == 0)
				print("torch: acpi: the embedded controller doesn't answer\n");
			if(!brief)
				ec.diedat = archns();
			ec.dead = 1;
			return -1;
		}
		if(ns > Ecspinus * 1000ULL)
			uacpi_kernel_sleep(1);
	}
	return 0;
}

static int
ecbyte(int cmd, int addr, u8 *v)
{
	if(ecwait(Ecibf, 0) < 0)
		return -1;
	outb(ec.cmd, cmd);
	if(ecwait(Ecibf, 0) < 0)
		return -1;
	outb(ec.data, addr);
	if(cmd == Ecwrite){
		if(ecwait(Ecibf, 0) < 0)
			return -1;
		outb(ec.data, *v);
		if(ecwait(Ecibf, 0) < 0)
			return -1;
	}else{
		if(ecwait(Ecobf, 1) < 0)
			return -1;
		*v = inb(ec.data);
	}
	ec.dead = 0;
	return 0;
}

static void
eclock(void)
{
	if(m->proc != nil)
		qlock(&ec.lk);
}

static void
ecunlock(void)
{
	if(m->proc != nil)
		qunlock(&ec.lk);
}

static uacpi_status
ecregion(uacpi_region_op op, uacpi_handle data)
{
	uacpi_region_rw_data *d;
	u64 v;
	u8 b;
	int i, r;

	switch(op){
	case UACPI_REGION_OP_ATTACH:
	case UACPI_REGION_OP_DETACH:
		return UACPI_STATUS_OK;
	case UACPI_REGION_OP_READ:
	case UACPI_REGION_OP_WRITE:
		break;
	default:
		return UACPI_STATUS_INVALID_ARGUMENT;
	}
	d = data;
	if(d->byte_width < 1 || d->byte_width > 8 || d->offset + d->byte_width > 256)
		return UACPI_STATUS_INVALID_ARGUMENT;
	r = 0;
	v = 0;
	eclock();
	for(i = 0; i < d->byte_width && r == 0; i++){
		b = d->value >> 8*i;
		r = ecbyte(op == UACPI_REGION_OP_READ ? Ecread : Ecwrite, d->offset + i, &b);
		v |= (u64)b << 8*i;
	}
	ecunlock();
	if(r < 0)
		return UACPI_STATUS_HARDWARE_TIMEOUT;
	if(op == UACPI_REGION_OP_READ)
		d->value = v;
	return UACPI_STATUS_OK;
}

/* at an interrupt */
static uacpi_interrupt_ret
ecgpe(uacpi_handle arg, uacpi_namespace_node *dev, uacpi_u16 idx)
{
	USED(arg);
	USED(dev);
	USED(idx);
	if(inb(ec.cmd) & Ecsci){
		__atomic_store_n(&ec.event, 1, __ATOMIC_RELEASE);
		uacpikick();
	}
	return UACPI_INTERRUPT_HANDLED | UACPI_GPE_REENABLE;
}

int
ecdue(void)
{
	return __atomic_load_n(&ec.event, __ATOMIC_ACQUIRE) || __atomic_load_n(&button.pressed, __ATOMIC_ACQUIRE);
}

/* its events: what it says each is, a byte, names the method to run, _Q and the byte (5.6.4.1) */
static void
ecevents(void)
{
	char name[8];
	uacpi_status s;
	int i, r;
	u8 q;

	__atomic_store_n(&ec.event, 0, __ATOMIC_SEQ_CST);
	for(i = 0; i < Ecqueries && (inb(ec.cmd) & Ecsci); i++){
		q = 0;
		eclock();
		r = ecwait(Ecibf, 0);
		if(r == 0){
			outb(ec.cmd, Ecquery);
			if((r = ecwait(Ecobf, 1)) == 0){
				q = inb(ec.data);
				ec.dead = 0;
			}
		}
		ecunlock();
		if(r < 0 || q == 0)
			return;
		snprint(name, sizeof name, "_Q%02X", q);
		s = uacpi_execute_simple(ec.node, name);
		if(s != UACPI_STATUS_OK && s != UACPI_STATUS_NOT_FOUND)
			failed(name, s);
	}
}

static uacpi_iteration_decision
ecport(void *a, uacpi_resource *r)
{
	u16 p;

	USED(a);
	if(r->type == UACPI_RESOURCE_TYPE_IO)
		p = r->io.minimum;
	else if(r->type == UACPI_RESOURCE_TYPE_FIXED_IO)
		p = r->fixed_io.address;
	else
		return UACPI_ITERATION_DECISION_CONTINUE;
	if(ec.nport == 0)
		ec.data = p;
	else if(ec.nport == 1)
		ec.cmd = p;
	ec.nport++;
	return UACPI_ITERATION_DECISION_CONTINUE;
}

static uacpi_iteration_decision
one(void *a, uacpi_namespace_node *n, uacpi_u32 depth)
{
	USED(depth);
	*(uacpi_namespace_node**)a = n;
	return UACPI_ITERATION_DECISION_BREAK;
}

/* before the namespace is initialised, whose methods may want it (6.5.4) */
static void
ecinit(void)
{
	uacpi_find_devices("PNP0C09", one, &ec.node);
	if(ec.node == nil)
		return;
	uacpi_for_each_device_resource(ec.node, "_CRS", ecport, nil);
	if(ec.nport < 2){
		print("torch: acpi: an embedded controller with no ports\n");
		ec.node = nil;
		return;
	}
	failed("the embedded controller", uacpi_install_address_space_handler(ec.node,
		UACPI_ADDRESS_SPACE_EMBEDDED_CONTROLLER, ecregion, nil));
}

static void
ecgpeinit(void)
{
	u64 gpe;

	if(ec.node == nil || integer(ec.node, "_GPE", &gpe) < 0)
		return;
	if(!failed("the embedded controller's event", uacpi_install_gpe_handler(nil, gpe,
	   UACPI_GPE_TRIGGERING_EDGE, ecgpe, nil)))
		uacpi_enable_gpe(nil, gpe);
	ec.event = 1;		/* it may have had some waiting */
	print("torch: acpi: embedded controller at %#x %#x, gpe %llu\n", ec.data, ec.cmd, gpe);
}

static void
press(void)
{
	__atomic_store_n(&button.pressed, 1, __ATOMIC_RELEASE);
	uacpikick();
}

/* the power button that's one of the chipset's fixed events: at an interrupt */
static uacpi_interrupt_ret
fixedbutton(uacpi_handle arg)
{
	USED(arg);
	press();
	return UACPI_INTERRUPT_HANDLED;
}

/* and the one that's a device */
static uacpi_status
devbutton(uacpi_handle arg, uacpi_namespace_node *n, uacpi_u64 v)
{
	USED(arg);
	USED(n);
	if(v == Notepower)
		press();
	return UACPI_STATUS_OK;
}

/*
 * Every device's: firmware says when the adapter, a battery or the lid
 * changes (and HP's of its WMI), and /dev/power is read afresh each time,
 * so it needs nothing done. uACPI would say on the console it had no one
 * to tell, at each.
 */
static uacpi_status
anydev(uacpi_handle arg, uacpi_namespace_node *n, uacpi_u64 v)
{
	USED(arg);
	USED(n);
	USED(v);
	return UACPI_STATUS_OK;
}

static uacpi_iteration_decision
buttondev(void *a, uacpi_namespace_node *n, uacpi_u32 depth)
{
	USED(a);
	USED(depth);
	uacpi_install_notify_handler(n, devbutton, nil);
	return UACPI_ITERATION_DECISION_CONTINUE;
}

static uacpi_iteration_decision
batdev(void *a, uacpi_namespace_node *n, uacpi_u32 depth)
{
	USED(a);
	USED(depth);
	if(nbat < Maxbat)
		bat[nbat++] = n;
	return UACPI_ITERATION_DECISION_CONTINUE;
}

static char *rootids[] = {"PNP0A08", "PNP0A03", nil};

/* the PCI bus that n is, or is a bridge to; -1 if it's neither, or isn't there */
static int
busof(uacpi_namespace_node *n, int depth)
{
	uacpi_u64 adr;
	u64 bbn;
	u32 bdf;
	int bus;

	if(n == nil || depth > 8)
		return -1;
	if(uacpi_device_matches_pnp_id(n, (const uacpi_char *const *)rootids))
		return integer(n, "_BBN", &bbn) == 0 ? (int)bbn & 0xff : 0;
	if(uacpi_eval_adr(n, &adr) != UACPI_STATUS_OK || (bus = busof(uacpi_namespace_node_parent(n), depth + 1)) < 0)
		return -1;
	bdf = bus<<8 | (adr >> 16 & 31)<<3 | (adr & 7);
	if(pcicfgr(bdf, 0, 2) == 0xffff || (pcicfgr(bdf, 0xe, 1) & 0x7f) != 1)
		return -1;
	bus = pcicfgr(bdf, 0x19, 1);
	return bus != 0 ? bus : -1;
}

/* is the PCI device n describes there? Firmware describes the adapters of every model it's for */
static int
present(uacpi_namespace_node *n)
{
	uacpi_u64 adr;
	int bus;

	if(uacpi_eval_adr(n, &adr) != UACPI_STATUS_OK || (bus = busof(uacpi_namespace_node_parent(n), 0)) < 0)
		return 0;
	return pcicfgr(bus<<8 | (adr >> 16 & 31)<<3 | (adr & 7), 0, 2) != 0xffff;
}

/*
 * The panel: the display output with brightnesses to choose from (B.5.2,
 * B.5.3). _BCL's first two numbers are those for the adapter and the
 * battery; the rest are the levels.
 */
static uacpi_iteration_decision
panel(void *a, uacpi_namespace_node *n, uacpi_u32 depth)
{
	uacpi_namespace_node *x;
	uacpi_object_array p;
	uacpi_object *o;
	int i, j, v;

	USED(a);
	USED(depth);
	if(lcd != nil || uacpi_namespace_node_find(n, "_BCL", &x) != UACPI_STATUS_OK ||
	   uacpi_namespace_node_find(n, "_BCM", &x) != UACPI_STATUS_OK || !present(uacpi_namespace_node_parent(n)))
		return UACPI_ITERATION_DECISION_CONTINUE;
	if(uacpi_eval_simple_package(n, "_BCL", &o) != UACPI_STATUS_OK)
		return UACPI_ITERATION_DECISION_CONTINUE;
	nlevel = 0;
	if(uacpi_object_get_package(o, &p) == UACPI_STATUS_OK)
		for(i = 2; i < (int)p.count && nlevel < Maxlevel; i++){
			v = element(&p, i);
			if(v < 0 || v > 100)
				continue;
			for(j = nlevel; j > 0 && level[j-1] > v; j--)
				level[j] = level[j-1];
			level[j] = v;
			nlevel++;
		}
	uacpi_object_unref(o);
	if(nlevel > 1)
		lcd = n;
	return UACPI_ITERATION_DECISION_CONTINUE;
}

/*
 * AML in a process that was in a system call: it's slow, and firmware that
 * waits for what isn't coming is given up on only after seconds
 * (UACPI_DEFAULT_LOOP_TIMEOUT_SECONDS), so it's not done with the big lock.
 */
static void
amlenter(void)
{
	bigunlock();
}

static void
amlleave(void)
{
	biglock();
}

/*
 * The backlight, from 0 to 100, as a place among the levels the panel has;
 * -1 if there's none it's told of by.
 */
int
archbacklight(void)
{
	u64 v;
	int i;

	if(!on || lcd == nil)
		return -1;
	amlenter();
	i = integer(lcd, "_BQC", &v);
	amlleave();
	if(i < 0)
		return -1;
	for(i = 0; i < nlevel - 1 && (u64)level[i] < v; i++)
		;
	return i * 100 / (nlevel - 1);
}

static int
setlevel(int v)
{
	uacpi_object_array args;
	uacpi_object *o;
	uacpi_status s;

	o = uacpi_object_create_integer(level[(v * (nlevel - 1) + 50) / 100]);
	if(o == nil)
		return -1;
	args.objects = &o;
	args.count = 1;
	s = uacpi_execute(lcd, "_BCM", &args);
	uacpi_object_unref(o);
	return s == UACPI_STATUS_OK ? 0 : -1;
}

int
archsetbacklight(int v)
{
	int r;

	if(!on || lcd == nil)
		return -1;
	amlenter();
	r = setlevel(v);
	amlleave();
	return r;
}

/*
 * Which interrupt line pin (0 is INTA#) of PCI device dev on bus comes to:
 * a root bus's, or a bridge's, has its own table, _PRT (6.2.13). A bus
 * with none is behind a bridge whose pins its devices' are wired to, each
 * device's one further round (PCI-to-PCI Bridge 1.2, 9.1).
 */
typedef struct Rootbus Rootbus;
struct Rootbus {
	int	bus;
	uacpi_namespace_node *node;
};

static uacpi_iteration_decision
rootbus(void *a, uacpi_namespace_node *n, uacpi_u32 depth)
{
	Rootbus *r;
	u64 bbn;

	USED(depth);
	r = a;
	if(integer(n, "_BBN", &bbn) < 0)
		bbn = 0;
	if((int)bbn == r->bus)
		r->node = n;
	return r->node != nil ? UACPI_ITERATION_DECISION_BREAK : UACPI_ITERATION_DECISION_CONTINUE;
}

typedef struct Child Child;
struct Child {
	u64	adr;
	uacpi_namespace_node *node;
};

static uacpi_iteration_decision
child(void *a, uacpi_namespace_node *n, uacpi_u32 depth)
{
	uacpi_u64 adr;
	Child *c;

	USED(depth);
	c = a;
	if(uacpi_eval_adr(n, &adr) != UACPI_STATUS_OK || adr != c->adr)
		return UACPI_ITERATION_DECISION_CONTINUE;
	c->node = n;
	return UACPI_ITERATION_DECISION_BREAK;
}

/* the bridge bus is behind, or nil */
static Pcidev*
bridgeto(int bus)
{
	Pcidev *p;

	for(p = pcilist; p != nil; p = p->next)
		if(p->hdr == 1 && pcicfgr(p->bdf, 0x19, 1) == (u32)bus)
			return p;
	return nil;
}

/* what ACPI calls bus, or nil */
static uacpi_namespace_node*
busnode(int bus, int depth)
{
	uacpi_namespace_node *n;
	Rootbus r;
	Pcidev *b;
	Child c;

	b = bridgeto(bus);
	if(b == nil){
		r.bus = bus;
		r.node = nil;
		uacpi_find_devices("PNP0A08", rootbus, &r);
		if(r.node == nil)
			uacpi_find_devices("PNP0A03", rootbus, &r);
		return r.node;
	}
	if(depth > 8 || (n = busnode(b->bdf >> 8, depth + 1)) == nil)
		return nil;
	c.adr = (b->bdf >> 3 & 31) << 16 | (b->bdf & 7);
	c.node = nil;
	uacpi_namespace_for_each_child(n, child, nil, UACPI_OBJECT_DEVICE_BIT, 1, &c);
	return c.node;
}

typedef struct Line Line;
struct Line {
	int	gsi;		/* -1: not known */
	int	level, low;
};

static uacpi_iteration_decision
linkirq(void *a, uacpi_resource *r)
{
	Line *l;

	l = a;
	if(r->type == UACPI_RESOURCE_TYPE_IRQ && r->irq.num_irqs > 0){
		l->gsi = r->irq.irqs[0];
		l->level = r->irq.triggering == UACPI_TRIGGERING_LEVEL;
		l->low = r->irq.polarity == UACPI_POLARITY_ACTIVE_LOW;
	}else if(r->type == UACPI_RESOURCE_TYPE_EXTENDED_IRQ && r->extended_irq.num_irqs > 0){
		l->gsi = r->extended_irq.irqs[0];
		l->level = r->extended_irq.triggering == UACPI_TRIGGERING_LEVEL;
		l->low = r->extended_irq.polarity == UACPI_POLARITY_ACTIVE_LOW;
	}else
		return UACPI_ITERATION_DECISION_CONTINUE;
	return UACPI_ITERATION_DECISION_BREAK;
}

/* the line for a pin, in t; PCI's are level triggered and active low, but a link device says what its own is */
static int
route(uacpi_pci_routing_table *t, int dev, int pin, Line *l)
{
	uacpi_pci_routing_table_entry *e;
	usize i;

	for(i = 0; i < t->num_entries; i++){
		e = &t->entries[i];
		if((int)(e->address >> 16) != dev || e->pin != pin)
			continue;
		l->level = l->low = 1;
		l->gsi = -1;
		if(e->source == nil)
			l->gsi = e->index;
		else{
			uacpi_for_each_device_resource(e->source, "_CRS", linkirq, l);
			if(l->gsi == 0)
				l->gsi = -1;	/* it isn't routed anywhere (6.2.13.1) */
		}
		return l->gsi >= 0 ? 0 : -1;
	}
	return -1;
}

int
archpciline(Pcidev *p, int pin, void (*f)(Ureg*, void*), void *arg, char *name)
{
	uacpi_pci_routing_table *t;
	uacpi_namespace_node *n;
	Pcidev *b;
	Line l;
	int bus, dev, i, r;

	if(!on || pin < 0 || pin > 3)
		return -1;
	bus = p->bdf >> 8;
	dev = p->bdf >> 3 & 31;
	for(i = 0; i < 16; i++){
		n = busnode(bus, 0);
		if(n != nil && uacpi_get_pci_routing_table(n, &t) == UACPI_STATUS_OK){
			r = route(t, dev, pin, &l);
			uacpi_free_pci_routing_table(t);
			if(r < 0)
				return -1;
			return gsienable(l.gsi, l.level, l.low, f, arg, name);
		}
		if((b = bridgeto(bus)) == nil)
			return -1;
		pin = (pin + dev) % 4;
		dev = b->bdf >> 3 & 31;
		bus = b->bdf >> 8;
	}
	return -1;
}

/* from pciarchinit, at boot: configuration space works, and nothing has been looked for in it yet */
void
amlinit(void)
{
	if(bootflag("acpi", "off") || bootinfo->rsdp == 0)
		return;
	if(failed("start", uacpi_initialize(0)))
		return;
	if(failed("the tables", uacpi_namespace_load()))
		return;
	if(uacpi_set_interrupt_model(UACPI_INTERRUPT_MODEL_IOAPIC) != UACPI_STATUS_OK)
		print("torch: acpi: the firmware won't have the IOAPIC\n");
	ecinit();
	if(failed("the namespace", uacpi_namespace_initialize()))
		return;
	on = 1;
	uacpi_install_fixed_event_handler(UACPI_FIXED_EVENT_POWER_BUTTON, fixedbutton, nil);
	uacpi_install_notify_handler(uacpi_namespace_root(), anydev, nil);
	uacpi_find_devices("PNP0C0C", buttondev, nil);
	uacpi_find_devices("PNP0C0A", batdev, nil);
	uacpi_find_devices("ACPI0003", one, &ac);
	uacpi_find_devices("PNP0C0D", one, &lid);
	uacpi_namespace_for_each_child(uacpi_namespace_root(), panel, nil, UACPI_OBJECT_DEVICE_BIT, UACPI_MAX_DEPTH_ANY, nil);
	/*
	 * Firmware's _BQC can say what it has kept, not what the panel is, until
	 * a _BCM (HP's said 10 of 100 with the panel at its brightest): so it's
	 * set, to the brightest, which firmware leaves a panel at
	 */
	if(lcd != nil && setlevel(100) < 0)
		print("torch: acpi: the backlight can't be set\n");
	ecgpeinit();
	failed("its events", uacpi_finalize_gpe_initialization());
	print("torch: acpi: aml%s%s%s%s\n", nbat > 0 ? " battery" : "", ac != nil ? " adapter" : "",
		lid != nil ? " lid" : "", lcd != nil ? " backlight" : "");
}

/* the process that does what interrupts ask for: AML, and the power button */
static void
amlproc(void *a)
{
	USED(a);
	bigunlock();
	schedwire(up, 0);	/* some firmware's SMIs want the first CPU */
	for(;;){
		if(__atomic_exchange_n(&button.pressed, 0, __ATOMIC_ACQ_REL)){
			print("torch: power button\n");
			biglock();
			poweroff();
			bigunlock();
		}
		if(__atomic_load_n(&ec.event, __ATOMIC_ACQUIRE))
			ecevents();
		uacpiwork();
	}
}

void
archpowerinit(void)
{
	if(on && kproc("acpi", amlproc, nil) == nil)
		print("torch: acpi: no memory for its process\n");
}

static char*
hours(char *buf, int n, u64 mins)
{
	snprint(buf, n, "%lluh%02llum", mins / 60, mins % 60);
	return buf;
}

/* a number from _BIF or _BST, or ? where the firmware doesn't know it */
static char*
num(char *buf, int n, u64 v)
{
	if(v == Unknown)
		snprint(buf, n, "?");
	else
		snprint(buf, n, "%llu", v);
	return buf;
}

/* a battery's line: "battery 64 discharging 5h12m", the percentage of what it can now hold */
static int
batline(char *buf, int n, uacpi_namespace_node *b)
{
	uacpi_object_array p;
	uacpi_object *o;
	u64 state, rate, left, full, design, pct, unit, bif;
	uacpi_u32 sta;
	char t[24], t1[24], t2[24], t3[24];
	int k;

	if(uacpi_eval_sta(b, &sta) == UACPI_STATUS_OK && (sta & Batpresent) == 0)
		return snprint(buf, n, "# battery none\n");
	full = design = unit = Unknown;
	if(uacpi_eval_simple_package(b, "_BIF", &o) == UACPI_STATUS_OK){
		if(uacpi_object_get_package(o, &p) == UACPI_STATUS_OK){
			unit = element(&p, 0);
			design = element(&p, 1);
			full = element(&p, 2);
		}
		uacpi_object_unref(o);
	}
	bif = full;
	if(full == Unknown || full == 0)
		full = design;
	state = 0;
	rate = left = Unknown;
	if(uacpi_eval_simple_package(b, "_BST", &o) == UACPI_STATUS_OK){
		if(uacpi_object_get_package(o, &p) == UACPI_STATUS_OK){
			state = element(&p, 0);
			rate = element(&p, 1);
			left = element(&p, 2);
		}
		uacpi_object_unref(o);
	}
	if(full == Unknown || full == 0 || left == Unknown)
		return snprint(buf, n, "# battery unknown\n");
	pct = left * 100 / full;
	if(pct > 100)
		pct = 100;
	k = snprint(buf, n, "# battery %llu %s", pct, state & Batdis ? "discharging" : state & Batchg ? "charging" : "full");
	if(rate != Unknown && rate != 0 && k < n){
		if(state & Batdis)
			k += snprint(buf + k, n - k, " %s", hours(t, sizeof t, left * 60 / rate));
		else if((state & Batchg) && full > left)
			k += snprint(buf + k, n - k, " %s", hours(t, sizeof t, (full - left) * 60 / rate));
	}
	if(design != Unknown && design != 0 && full < design && k < n)
		k += snprint(buf + k, n - k, " holds %llu%%", full * 100 / design);
	if(k < n)
		k += snprint(buf + k, n - k, "\n");
	/* and the numbers as the firmware said them (10.2.2.1, 10.2.2.11), for when the line doesn't look right */
	if(k < n)
		k += snprint(buf + k, n - k, "# capacity %s design %s full %s now %s rate %s\n",
			unit == 0 ? "mWh" : unit == 1 ? "mAh" : "?", num(t, sizeof t, design), num(t1, sizeof t1, bif),
			num(t2, sizeof t2, left), num(t3, sizeof t3, rate));
	return k;
}

/* /dev/power's state, each line a fact; in a process */
int
archpower(char *buf, int n)
{
	u64 v;
	int i, k;

	k = 0;
	buf[0] = 0;
	if(!on)
		return 0;
	amlenter();
	if(ac != nil && integer(ac, "_PSR", &v) == 0)
		k += snprint(buf + k, n - k, "# ac %s\n", v ? "on" : "off");
	for(i = 0; i < nbat && k < n; i++)
		k += batline(buf + k, n - k, bat[i]);
	if(lid != nil && integer(lid, "_LID", &v) == 0 && k < n)
		k += snprint(buf + k, n - k, "# lid %s\n", v ? "open" : "closed");
	amlleave();
	return k < n ? k : n - 1;
}

/*
 * _PTS and the rest, which are AML and want other processes: while there
 * are some. If it fails the machine may go off all the same. On the first
 * CPU, so that ACPI's interrupt, which comes there, isn't in the middle of
 * anything when the others are stopped. -1 if there's no turning it off.
 */
int
archpoweroffprep(void)
{
	int big;

	if(!on)
		return -1;
	if((big = up->big) != 0)
		amlenter();
	schedwire(up, 0);
	failed("preparing to go off", uacpi_prepare_for_sleep_state(UACPI_SLEEP_STATE_S5));
	if(big)
		amlleave();
	return 0;
}

/* and off, with nothing else running. Returns if that didn't do it */
void
archpoweroff(void)
{
	int s;

	if(!on)
		return;
	s = splhi();
	failed("off", uacpi_enter_sleep_state(UACPI_SLEEP_STATE_S5));
	splx(s);
}
