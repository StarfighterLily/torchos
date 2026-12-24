#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "io.h"

#define LIMINE_API_REVISION 3
#include <limine.h>

/*
 * The Limine boot path: the loader finds the requests below in the kernel's
 * image, fills in each one's response, and jumps to _start in long mode with
 * interrupts off, on a stack of its own, with the kernel mapped at its link
 * address and physical memory mapped at the direct map's offset.
 * This file turns the responses into a Bootinfo and calls main().
 *
 * Base revision 3: the direct map covers usable, loader, kernel and
 * framebuffer ranges only (not reserved or ACPI ones: mmu.c must map those
 * itself), and the RSDP is given as a physical address.
 *
 * Everything the responses point to is in loader memory (Mloader), which
 * must be left alone until Bootinfo has been copied somewhere of ours.
 */

#define REQ __attribute__((used, section(".limine_requests")))

__attribute__((used, section(".limine_requests_start")))
static volatile LIMINE_REQUESTS_START_MARKER	/* Limine's macros end with their ; */

REQ static volatile LIMINE_BASE_REVISION(3)

REQ static volatile struct limine_stack_size_request stackreq = {
	.id = LIMINE_STACK_SIZE_REQUEST,
	.stack_size = 64*KB,
};
REQ static volatile struct limine_memmap_request memreq = { .id = LIMINE_MEMMAP_REQUEST };
REQ static volatile struct limine_hhdm_request hhdmreq = { .id = LIMINE_HHDM_REQUEST };
REQ static volatile struct limine_framebuffer_request fbreq = { .id = LIMINE_FRAMEBUFFER_REQUEST };
REQ static volatile struct limine_rsdp_request rsdpreq = { .id = LIMINE_RSDP_REQUEST };
REQ static volatile struct limine_module_request modreq = { .id = LIMINE_MODULE_REQUEST };
REQ static volatile struct limine_executable_cmdline_request cmdreq = { .id = LIMINE_EXECUTABLE_CMDLINE_REQUEST };
REQ static volatile struct limine_firmware_type_request fwreq = { .id = LIMINE_FIRMWARE_TYPE_REQUEST };
REQ static volatile struct limine_date_at_boot_request datereq = { .id = LIMINE_DATE_AT_BOOT_REQUEST };
REQ static volatile struct limine_executable_address_request addrreq = { .id = LIMINE_EXECUTABLE_ADDRESS_REQUEST };
REQ static volatile struct limine_mp_request mpreq = { .id = LIMINE_MP_REQUEST };
REQ static volatile struct limine_executable_file_request filereq = { .id = LIMINE_EXECUTABLE_FILE_REQUEST };

__attribute__((used, section(".limine_requests_end")))
static volatile LIMINE_REQUESTS_END_MARKER

enum {
	Maxmem	= 256,
	Maxmod	= 8,
	Maxcpu	= 64,
};

static Bootinfo bi;
static Memrange mem[Maxmem];
static Module mods[Maxmod];
static Cpuinfo cpus[Maxcpu];

static int memtype[] = {
	[LIMINE_MEMMAP_USABLE] = Musable,
	[LIMINE_MEMMAP_RESERVED] = Mreserved,
	[LIMINE_MEMMAP_ACPI_RECLAIMABLE] = Macpireclaim,
	[LIMINE_MEMMAP_ACPI_NVS] = Macpinvs,
	[LIMINE_MEMMAP_BAD_MEMORY] = Mbad,
	[LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE] = Mloader,
	[LIMINE_MEMMAP_EXECUTABLE_AND_MODULES] = Mkernel,
	[LIMINE_MEMMAP_FRAMEBUFFER] = Mfb,
};

static void
memory(void)
{
	struct limine_memmap_response *r;
	struct limine_memmap_entry *e;

	r = memreq.response;
	if(r == nil)
		return;
	for(u64 i = 0; i < r->entry_count && bi.nmem < Maxmem; i++){
		e = r->entries[i];
		mem[bi.nmem].base = e->base;
		mem[bi.nmem].len = e->length;
		mem[bi.nmem].type = e->type < nelem(memtype) ? memtype[e->type] : Mreserved;
		bi.nmem++;
	}
	bi.mem = mem;
}

static void
framebuffer(void)
{
	struct limine_framebuffer *f;

	if(fbreq.response == nil || fbreq.response->framebuffer_count == 0)
		return;
	f = fbreq.response->framebuffers[0];
	if(f->memory_model != LIMINE_FRAMEBUFFER_RGB)
		return;
	bi.fb.va = f->address;
	bi.fb.pa = (uintptr)f->address - bi.hhdm;
	bi.fb.width = f->width;
	bi.fb.height = f->height;
	bi.fb.stride = f->pitch;
	bi.fb.bpp = f->bpp;
	bi.fb.rsize = f->red_mask_size;
	bi.fb.rshift = f->red_mask_shift;
	bi.fb.gsize = f->green_mask_size;
	bi.fb.gshift = f->green_mask_shift;
	bi.fb.bsize = f->blue_mask_size;
	bi.fb.bshift = f->blue_mask_shift;
}

static void
modules(void)
{
	struct limine_module_response *r;
	struct limine_file *f;

	r = modreq.response;
	if(r == nil)
		return;
	for(u64 i = 0; i < r->module_count && bi.nmods < Maxmod; i++){
		f = r->modules[i];
		mods[bi.nmods].name = f->path;
		mods[bi.nmods].args = f->string;
		mods[bi.nmods].va = f->address;
		mods[bi.nmods].len = f->size;
		bi.nmods++;
	}
	bi.mods = mods;
	/* the kernel's own file, as it is on the boot medium: kept, as the modules are, for inst */
	if(filereq.response != nil && (f = filereq.response->executable_file) != nil){
		bi.kfile.name = f->path;
		bi.kfile.args = f->string;
		bi.kfile.va = f->address;
		bi.kfile.len = f->size;
	}
}

/*
 * The other CPUs: the loader has them spinning in a loop of its own until
 * each is given somewhere to go, in its limine_mp_info. They come here, on
 * the loader's stacks and page tables, which stay (Mloader is never
 * reused). One that isn't to be used must be sent somewhere too (archcpus
 * halts it): spinning keeps a core of a laptop, or of a virtual machine's
 * host, busy doing nothing, and under VirtualBox on Hyper-V stops the first
 * CPU's timer from waking it out of a halt.
 */
static struct {
	void	(*fn)(void*);
	void	*arg;
} start[Maxcpu];

static void
started(struct limine_mp_info *info)
{
	u64 i;

	fpuon();	/* before any other C: cpu.S */
	i = info->extra_argument;
	start[i].fn(start[i].arg);
	archhalt();
}

static void
park(struct limine_mp_info *info)
{
	USED(info);
	fpuon();	/* before any other C, as each CPU's entry has it: cpu.S */
	archhalt();
}

void
bootcpustart(Cpuinfo *c, void (*fn)(void*), void *arg)
{
	struct limine_mp_info *info;

	start[c - cpus].fn = fn;
	start[c - cpus].arg = arg;
	info = c->how;
	info->extra_argument = c - cpus;
	__atomic_store_n(&info->goto_address, started, __ATOMIC_SEQ_CST);
}

static void
processors(void)
{
	struct limine_mp_response *r;

	r = mpreq.response;
	if(r == nil){
		/* the loader started none: there's still the one we're on */
		bi.ncpus = 1;
		bi.cpus = cpus;
		return;
	}
	for(u64 i = 0; i < r->cpu_count; i++){
		if(bi.ncpus < Maxcpu){
			cpus[bi.ncpus].id = r->cpus[i]->lapic_id;
			cpus[bi.ncpus].how = r->cpus[i];
			bi.ncpus++;
		}else if(r->cpus[i]->lapic_id != r->bsp_lapic_id)
			__atomic_store_n(&r->cpus[i]->goto_address, park, __ATOMIC_SEQ_CST);
	}
	bi.cpus = cpus;
}

void
_start(void)
{
	fpuon();	/* before any other C: cpu.S */
	/*
	 * A loader too old for base revision 3 leaves the marker alone.
	 * There's no console yet to say so; stopping here beats running on
	 * with responses laid out differently from what this file expects.
	 */
	if(!LIMINE_BASE_REVISION_SUPPORTED)
		archhalt();

	bi.loader = "limine";
	if(fwreq.response != nil)
		bi.loader = fwreq.response->firmware_type == LIMINE_FIRMWARE_TYPE_X86BIOS ? "limine bios" : "limine uefi";
	if(hhdmreq.response != nil)
		bi.hhdm = hhdmreq.response->offset;
	if(addrreq.response != nil)
		bi.kpa = addrreq.response->physical_base + ((uintptr)text - addrreq.response->virtual_base);
	memory();
	framebuffer();
	modules();
	processors();
	if(rsdpreq.response != nil)
		bi.rsdp = rsdpreq.response->address;
	bi.cmdline = cmdreq.response != nil ? cmdreq.response->cmdline : "";
	if(datereq.response != nil)
		bi.boottime = datereq.response->timestamp;

	main(&bi);
	archhalt();
}
