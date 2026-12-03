#include "uacpi.h"
#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

/*
 * What uACPI (third_party/uacpi) asks of a kernel: its kernel_api.h, whose
 * comments say what each is to do. aml.c is what Torch asks of uACPI.
 *
 * It's used first at boot, before there are processes, with interrupts off:
 * then nothing can be waited for, since nothing else runs, and what would
 * sleep spins. After that it's in processes: deferred work in one of its
 * own (aml.c's amlproc, which calls uacpiwork).
 */

typedef struct Sem Sem;
typedef struct Semwait Semwait;
typedef struct Work Work;
typedef struct Irq Irq;

/* a counting semaphore. Each that waits has a Semwait on its stack, off the list by the time it goes on */
struct Semwait {
	Rendez	r;
	int	got;
	Semwait	*next;
};
struct Sem {
	Lock	l;
	u32	n;
	Semwait	*wait;
};

struct Work {
	Work	*next;
	uacpi_work_handler f;
	uacpi_handle arg;
};

struct Irq {
	uacpi_interrupt_handler f;
	uacpi_handle arg;
};

enum {
	Forever	= 0xffff,	/* a semaphore's timeout */
	Iohandle = 1<<16,	/* so that a port's handle, and a PCI function's, is never nil */
	Slowms	= 1000*1000,
	Spinms	= 1000,		/* where for ever would be */
};

static struct {
	Lock	l;
	Work	*head, *tail;
	int	running;
	Rendez	r;		/* the process that does it */
} work;

/*
 * Where physical memory is seen: what the memory map says is RAM, tables
 * or the firmware's own memory, cached, where the direct map has it; and
 * anything else as a device's.
 */
static int
isram(u64 pa, usize len)
{
	Memrange *r;

	for(r = bootinfo->mem; r < bootinfo->mem + bootinfo->nmem; r++)
		if(r->type != Mreserved && r->type != Mbad && r->type != Mfb &&
		   pa >= r->base && pa + len <= r->base + r->len)
			return 1;
	return 0;
}

void*
uacpi_kernel_map(uacpi_phys_addr pa, uacpi_size len)
{
	void *v;

	if(isram(pa, len)){
		for(u64 a = PGTRUNC(pa); a < pa + len; a += PGSIZE)
			if(kmappa((uintptr)KADDR(a)) == ~0UL)
				goto device;
		return KADDR(pa);
	}
device:
	v = vmap(pa, len);
	return v == nil ? UACPI_MAP_FAILED : v;
}

void
uacpi_kernel_unmap(void *v, uacpi_size len)
{
	if((uintptr)v >= VMAP && (uintptr)v < VMAP + VMAPSIZE)
		vunmap(v, len);
}

uacpi_status
uacpi_kernel_get_rsdp(uacpi_phys_addr *pa)
{
	if(bootinfo->rsdp == 0)
		return UACPI_STATUS_NOT_FOUND;
	*pa = bootinfo->rsdp;
	return UACPI_STATUS_OK;
}

void
uacpi_kernel_log(uacpi_log_level level, const uacpi_char *s)
{
	int n;

	USED(level);
	n = strlen(s);
	if(n > 0 && s[n-1] == '\n')
		n--;
	print("torch: acpi: %.*s\n", n, s);
}

void*
uacpi_kernel_alloc(uacpi_size n)
{
	return malloc(n);
}

void
uacpi_kernel_free(void *p)
{
	free(p);
}

/*
 * Devices' memory. The HP laptop's AML reaches PCI's configuration space as
 * memory, in which AMD's CPUs want every access to be by eax (pci.c).
 */
uacpi_u8
uacpi_kernel_mmio_read8(void *p)
{
	uacpi_u8 v;

	__asm__ volatile("movb %1, %%al" : "=a"(v) : "m"(*(volatile uacpi_u8*)p));
	return v;
}

void
uacpi_kernel_mmio_write8(void *p, uacpi_u8 v)
{
	__asm__ volatile("movb %%al, %0" : "=m"(*(volatile uacpi_u8*)p) : "a"(v));
}

uacpi_u16
uacpi_kernel_mmio_read16(void *p)
{
	uacpi_u16 v;

	__asm__ volatile("movw %1, %%ax" : "=a"(v) : "m"(*(volatile uacpi_u16*)p));
	return v;
}

void
uacpi_kernel_mmio_write16(void *p, uacpi_u16 v)
{
	__asm__ volatile("movw %%ax, %0" : "=m"(*(volatile uacpi_u16*)p) : "a"(v));
}

uacpi_u32
uacpi_kernel_mmio_read32(void *p)
{
	uacpi_u32 v;

	__asm__ volatile("movl %1, %%eax" : "=a"(v) : "m"(*(volatile uacpi_u32*)p));
	return v;
}

void
uacpi_kernel_mmio_write32(void *p, uacpi_u32 v)
{
	__asm__ volatile("movl %%eax, %0" : "=m"(*(volatile uacpi_u32*)p) : "a"(v));
}

uacpi_u64
uacpi_kernel_mmio_read64(void *p)
{
	uacpi_u64 v;

	__asm__ volatile("movq %1, %%rax" : "=a"(v) : "m"(*(volatile uacpi_u64*)p));
	return v;
}

void
uacpi_kernel_mmio_write64(void *p, uacpi_u64 v)
{
	__asm__ volatile("movq %%rax, %0" : "=m"(*(volatile uacpi_u64*)p) : "a"(v));
}

/* PCI configuration space: of the one segment there is */
uacpi_status
uacpi_kernel_pci_device_open(uacpi_pci_address a, uacpi_handle *h)
{
	u32 bdf;

	bdf = a.bus<<8 | a.device<<3 | a.function;
	if(a.segment != 0 || pcicfgr(bdf, 0, 2) == 0xffff)
		return UACPI_STATUS_NOT_FOUND;
	*h = (uacpi_handle)(uintptr)(bdf | Iohandle);
	return UACPI_STATUS_OK;
}

void
uacpi_kernel_pci_device_close(uacpi_handle h)
{
	USED(h);
}

static u32
bdfof(uacpi_handle h)
{
	return (uintptr)h & (Iohandle - 1);
}

uacpi_status
uacpi_kernel_pci_read8(uacpi_handle h, uacpi_size off, uacpi_u8 *v)
{
	*v = pcicfgr(bdfof(h), off, 1);
	return UACPI_STATUS_OK;
}

uacpi_status
uacpi_kernel_pci_read16(uacpi_handle h, uacpi_size off, uacpi_u16 *v)
{
	*v = pcicfgr(bdfof(h), off, 2);
	return UACPI_STATUS_OK;
}

uacpi_status
uacpi_kernel_pci_read32(uacpi_handle h, uacpi_size off, uacpi_u32 *v)
{
	*v = pcicfgr(bdfof(h), off, 4);
	return UACPI_STATUS_OK;
}

uacpi_status
uacpi_kernel_pci_write8(uacpi_handle h, uacpi_size off, uacpi_u8 v)
{
	pcicfgw(bdfof(h), off, 1, v);
	return UACPI_STATUS_OK;
}

uacpi_status
uacpi_kernel_pci_write16(uacpi_handle h, uacpi_size off, uacpi_u16 v)
{
	pcicfgw(bdfof(h), off, 2, v);
	return UACPI_STATUS_OK;
}

uacpi_status
uacpi_kernel_pci_write32(uacpi_handle h, uacpi_size off, uacpi_u32 v)
{
	pcicfgw(bdfof(h), off, 4, v);
	return UACPI_STATUS_OK;
}

/* I/O ports */
uacpi_status
uacpi_kernel_io_map(uacpi_io_addr base, uacpi_size len, uacpi_handle *h)
{
	if(base > 0xffff || len > 0x10000 - base)
		return UACPI_STATUS_INVALID_ARGUMENT;
	*h = (uacpi_handle)(uintptr)(base | Iohandle);
	return UACPI_STATUS_OK;
}

void
uacpi_kernel_io_unmap(uacpi_handle h)
{
	USED(h);
}

static u16
portof(uacpi_handle h, usize off)
{
	return ((uintptr)h & (Iohandle - 1)) + off;
}

uacpi_status
uacpi_kernel_io_read8(uacpi_handle h, uacpi_size off, uacpi_u8 *v)
{
	*v = inb(portof(h, off));
	return UACPI_STATUS_OK;
}

uacpi_status
uacpi_kernel_io_read16(uacpi_handle h, uacpi_size off, uacpi_u16 *v)
{
	*v = inw(portof(h, off));
	return UACPI_STATUS_OK;
}

uacpi_status
uacpi_kernel_io_read32(uacpi_handle h, uacpi_size off, uacpi_u32 *v)
{
	*v = inl(portof(h, off));
	return UACPI_STATUS_OK;
}

uacpi_status
uacpi_kernel_io_write8(uacpi_handle h, uacpi_size off, uacpi_u8 v)
{
	outb(portof(h, off), v);
	return UACPI_STATUS_OK;
}

uacpi_status
uacpi_kernel_io_write16(uacpi_handle h, uacpi_size off, uacpi_u16 v)
{
	outw(portof(h, off), v);
	return UACPI_STATUS_OK;
}

uacpi_status
uacpi_kernel_io_write32(uacpi_handle h, uacpi_size off, uacpi_u32 v)
{
	outl(portof(h, off), v);
	return UACPI_STATUS_OK;
}

/* time */
uacpi_u64
uacpi_kernel_get_nanoseconds_since_boot(void)
{
	return archns();
}

static void
spin(u64 ns)
{
	u64 t;

	for(t = archns(); archns() - t < ns; )
		pause();
}

void
uacpi_kernel_stall(uacpi_u8 usec)
{
	spin(usec * 1000ULL);
}

extern int stopping;	/* smp.c */

static int
cansleep(void)
{
	return m->proc != nil && m->intrlevel == 0 && !stopping;	/* nor once the other CPUs have been stopped */
}

void
uacpi_kernel_sleep(uacpi_u64 ms)
{
	if(cansleep())
		waitms(ms);
	else
		spin(ms * 1000000);
}

/* threads, locks and semaphores */
uacpi_thread_id
uacpi_kernel_get_thread_id(void)
{
	return m->proc != nil ? (void*)m->proc : (void*)1;
}

uacpi_interrupt_state
uacpi_kernel_disable_interrupts(void)
{
	return splhi();
}

void
uacpi_kernel_restore_interrupts(uacpi_interrupt_state s)
{
	splx(s);
}

uacpi_handle
uacpi_kernel_create_spinlock(void)
{
	return malloc(sizeof(Lock));
}

void
uacpi_kernel_free_spinlock(uacpi_handle h)
{
	free(h);
}

uacpi_cpu_flags
uacpi_kernel_lock_spinlock(uacpi_handle h)
{
	ilock(h);
	return 0;
}

void
uacpi_kernel_unlock_spinlock(uacpi_handle h, uacpi_cpu_flags flags)
{
	USED(flags);
	iunlock(h);
}

uacpi_handle
uacpi_kernel_create_semaphore(uacpi_u32 n)
{
	Sem *s;

	s = malloc(sizeof *s);
	if(s != nil)
		s->n = n;
	return s;
}

void
uacpi_kernel_free_semaphore(uacpi_handle h)
{
	free(h);
}

/* where nobody else can run; though firmware may, and interrupts if they're on */
static uacpi_status
spinsem(Sem *s, u16 ms)
{
	u64 t;

	for(t = archns(); archns() - t < (ms == Forever ? Spinms : ms) * 1000000ULL; pause()){
		ilock(&s->l);
		if(s->n > 0){
			s->n--;
			iunlock(&s->l);
			return UACPI_STATUS_OK;
		}
		iunlock(&s->l);
	}
	return UACPI_STATUS_TIMEOUT;
}

static int
semgot(void *a)
{
	return __atomic_load_n(&((Semwait*)a)->got, __ATOMIC_ACQUIRE);
}

uacpi_status
uacpi_kernel_wait_for_semaphore(uacpi_handle h, uacpi_u16 ms)
{
	Semwait w, **l;
	u64 t;
	Sem *s;

	s = h;
	ilock(&s->l);
	if(s->n > 0){
		s->n--;
		iunlock(&s->l);
		return UACPI_STATUS_OK;
	}
	if(ms == 0 || !cansleep()){
		iunlock(&s->l);
		return ms == 0 ? UACPI_STATUS_TIMEOUT : spinsem(s, ms);
	}
	memset(&w, 0, sizeof w);
	for(l = &s->wait; *l != nil; l = &(*l)->next)
		;
	*l = &w;
	iunlock(&s->l);
	t = archns();
	do
		tsleepkeep(&w.r, semgot, &w, ms == Forever ? Slowms : ms);
	while(!semgot(&w) && (ms == Forever || archns() - t < ms * 1000000ULL));
	ilock(&s->l);		/* and whoever gave it has done with w */
	if(!w.got)
		for(l = &s->wait; *l != nil; l = &(*l)->next)
			if(*l == &w){
				*l = w.next;
				break;
			}
	iunlock(&s->l);
	return w.got ? UACPI_STATUS_OK : UACPI_STATUS_TIMEOUT;
}

void
uacpi_kernel_signal_semaphore(uacpi_handle h)
{
	Semwait *w;
	Sem *s;

	s = h;
	ilock(&s->l);
	if((w = s->wait) != nil){
		s->wait = w->next;
		__atomic_store_n(&w->got, 1, __ATOMIC_RELEASE);
		wakeup(&w->r);
	}else
		s->n++;
	iunlock(&s->l);
}

uacpi_status
uacpi_kernel_handle_firmware_request(uacpi_firmware_request *r)
{
	if(r->type == UACPI_FIRMWARE_REQUEST_TYPE_FATAL)
		print("torch: acpi: the firmware says it's fatal: type %u code %u arg %llu\n",
			r->fatal.type, r->fatal.code, (u64)r->fatal.arg);
	return UACPI_STATUS_OK;
}

/* the one interrupt, the SCI */
static void
irqintr(Ureg *u, void *a)
{
	Irq *q;

	USED(u);
	q = a;
	if(q->f != nil)
		q->f(q->arg);
}

uacpi_status
uacpi_kernel_install_interrupt_handler(uacpi_u32 irq, uacpi_interrupt_handler f, uacpi_handle arg, uacpi_handle *h)
{
	Irq *q;

	q = malloc(sizeof *q);
	if(q == nil)
		return UACPI_STATUS_OUT_OF_MEMORY;
	q->f = f;
	q->arg = arg;
	/* low and level unless an override says otherwise (ACPI 6.5, 5.2.9, SCI_INT) */
	if(scienable(irq, irqintr, q, "acpi") < 0){
		free(q);
		return UACPI_STATUS_INTERNAL_ERROR;
	}
	*h = q;
	return UACPI_STATUS_OK;
}

uacpi_status
uacpi_kernel_uninstall_interrupt_handler(uacpi_interrupt_handler f, uacpi_handle h)
{
	USED(f);
	((Irq*)h)->f = nil;	/* it's called no more; a vector's list only grows */
	return UACPI_STATUS_OK;
}

/* deferred work */
uacpi_handle
uacpi_kernel_create_work_item(void)
{
	return malloc(sizeof(Work));
}

void
uacpi_kernel_free_work_item(uacpi_handle h)
{
	free(h);
}

void
uacpi_kernel_schedule_work(uacpi_work_type type, uacpi_handle h, uacpi_work_handler f, uacpi_handle arg)
{
	Work *w;

	USED(type);		/* all of it is done on CPU 0 */
	w = h;
	ilock(&work.l);
	w->f = f;
	w->arg = arg;
	w->next = nil;
	if(work.head == nil)
		work.head = w;
	else
		work.tail->next = w;
	work.tail = w;
	iunlock(&work.l);
	wakeup(&work.r);
}

static int
workdue(void *a)
{
	USED(a);
	return __atomic_load_n(&work.head, __ATOMIC_ACQUIRE) != nil || ecdue();
}

/* all the work there is, then wait for more */
void
uacpiwork(void)
{
	uacpi_work_handler f;
	uacpi_handle arg;

	for(;;){
		ilock(&work.l);
		if(work.head == nil){
			work.running = 0;
			iunlock(&work.l);
			break;
		}
		work.running = 1;
		f = work.head->f;
		arg = work.head->arg;
		work.head = work.head->next;
		iunlock(&work.l);
		f(arg);		/* it may free the item */
	}
	tsleepkeep(&work.r, workdue, nil, Slowms);
}

void
uacpikick(void)
{
	wakeup(&work.r);
}

uacpi_status
uacpi_kernel_wait_for_work_completion(void)
{
	while(cansleep() && (__atomic_load_n(&work.head, __ATOMIC_ACQUIRE) != nil || work.running))
		uacpi_kernel_sleep(1);
	return UACPI_STATUS_OK;
}
