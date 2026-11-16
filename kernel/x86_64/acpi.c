#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "io.h"
#include "fns.h"

/*
 * ACPI's static tables (docs/platforms.md, "x86-64: ACPI tables and PCI"):
 * what the firmware wrote down about the machine. The RSDP points at the
 * XSDT (or the older RSDT), a list of tables each beginning with the same
 * 36-byte header. Four are read here:
 *	APIC (the MADT)	the local APIC, the IOAPICs, and which of their
 *			inputs the ISA interrupts are wired to;
 *	HPET		where the high precision event timer is;
 *	MCFG		where PCI Express configuration space is (for N5);
 *	FACP (the FADT)	the reset register, whether there's an i8042, and
 *			which CMOS register holds the century.
 * Layouts are from the ACPI Specification 6.5, chapter 5 ("ACPI Software
 * Programming Model"), and for the HPET table from Intel's IA-PC HPET
 * Specification 1.0a, section 3.2.4. Offsets are written as the
 * specification's tables give them.
 *
 * Everything else in ACPI is AML bytecode, which waits for uACPI (N10).
 *
 * Tables are packed with no regard for alignment, so fields are read a
 * byte at a time.
 */

enum {
	Hdrsize	= 36,		/* signature[4] length[4] revision checksum oemid[6] oemtableid[8] ... */
};

Acpi acpi;

static u32
le16(uchar *p)
{
	return p[0] | p[1] << 8;
}

static u32
le32(uchar *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
}

static u64
le64(uchar *p)
{
	return le32(p) | (u64)le32(p + 4) << 32;
}

static int
sum(uchar *p, usize n)
{
	uchar s;

	s = 0;
	for(usize i = 0; i < n; i++)
		s += p[i];
	return s;
}

/* a pointer to physical memory that may be in no range of the memory map (firmware isn't always careful) */
static void*
tabmap(u64 pa, usize len)
{
	for(u64 a = PGTRUNC(pa); a < pa + len; a += PGSIZE)
		if(kmappa((uintptr)KADDR(a)) == ~0UL)
			return vmap(pa, len);
	return KADDR(pa);
}

/* the table at pa if it's whole and its bytes sum to zero, as every table's must */
static uchar*
table(u64 pa)
{
	uchar *t;
	u32 len;

	if(pa == 0 || (t = tabmap(pa, Hdrsize)) == nil)
		return nil;
	len = le32(t + 4);
	if(len < Hdrsize || len > 16*MB || (t = tabmap(pa, len)) == nil)
		return nil;
	if(sum(t, len) != 0){
		print("torch: acpi: table %.4s at %#llx has a bad checksum\n", (char*)t, pa);
		return nil;
	}
	return t;
}

/* MADT: 5.2.12. After the header, the local APIC's address and flags, then entries of {type, length, ...} */
static void
madt(uchar *t, u32 len)
{
	uchar *p, *e;
	u32 irq;

	if(len < 44)
		return;
	acpi.lapicpa = le32(t + 36);
	e = t + len;
	for(p = t + 44; p + 2 <= e && p[1] >= 2 && p + p[1] <= e; p += p[1]){
		switch(p[0]){
		case 0:		/* a processor's local APIC: usable if enabled (bit 0) or it can be brought online (bit 1) */
			if(p[1] >= 8 && (le32(p + 4) & 3))
				acpi.ncpu++;
			break;
		case 1:		/* an IOAPIC: id, reserved, address[4], first global interrupt[4] */
			if(p[1] >= 12 && acpi.nioapic < Maxioapic){
				acpi.ioapic[acpi.nioapic].pa = le32(p + 4);
				acpi.ioapic[acpi.nioapic].gsibase = le32(p + 8);
				acpi.nioapic++;
			}
			break;
		case 2:		/* an ISA interrupt wired elsewhere: bus, source, global interrupt[4], flags[2] */
			if(p[1] < 10)
				break;
			irq = p[3];
			if(irq < Nisa){
				acpi.isa[irq].gsi = le32(p + 4);
				acpi.isa[irq].flags = le16(p + 8);
			}
			break;
		case 5:		/* the local APIC is somewhere above 4 GB: reserved[2], address[8] */
			if(p[1] >= 12)
				acpi.lapicpa = le64(p + 4);
			break;
		case 9:		/* a processor with an x2APIC id: reserved[2], id[4], flags[4] */
			if(p[1] >= 16 && (le32(p + 8) & 3))
				acpi.ncpu++;
			break;
		}
	}
}

/* FADT: 5.2.9. Fields past the end of an older, shorter table aren't there to read */
static void
fadt(uchar *t, u32 len)
{
	enum {
		Century	= 108,
		Bootarch = 109,		/* IAPC_BOOT_ARCH[2]: bit 1 says there is an 8042 */
		Flags	= 112,		/* bit 10: the reset register is supported */
		Resetreg = 116,		/* a generic address: space, bit width, bit offset, access size, address[8] */
		Resetval = 128,
	};

	if(len > Century)
		acpi.century = t[Century];
	/* the boot flags were added with revision 3 of the table (ACPI 2.0); before that the bytes mean nothing */
	if(len >= Bootarch + 2 && t[8] >= 3)
		acpi.no8042 = !(le16(t + Bootarch) & 2);
	if(len > Resetval && (le32(t + Flags) & 1<<10)){
		acpi.reset.space = t[Resetreg];
		acpi.reset.addr = le64(t + Resetreg + 4);
		acpi.resetval = t[Resetval];
		acpi.hasreset = acpi.reset.space <= Gaspci && acpi.reset.addr != 0;
	}
}

void
acpiinit(void)
{
	uchar *r, *root, *t;
	u64 pa;
	u32 len, esize;
	int rev, ntab;

	/* an ISA interrupt is on the line with its own number unless the MADT says otherwise */
	for(int i = 0; i < Nisa; i++)
		acpi.isa[i].gsi = i;

	/* the RSDP (5.2.5.3): "RSD PTR ", checksum of the first 20 bytes, oemid[6], revision, RSDT[4], length[4], XSDT[8] */
	if(bootinfo->rsdp == 0 || (r = tabmap(bootinfo->rsdp, 36)) == nil){
		print("torch: acpi: no tables\n");
		return;
	}
	if(memcmp(r, "RSD PTR ", 8) != 0 || sum(r, 20) != 0){
		print("torch: acpi: the RSDP at %#llx isn't one\n", bootinfo->rsdp);
		return;
	}
	rev = r[15];
	root = nil;
	esize = 8;
	if(rev >= 2)
		root = table(le64(r + 24));
	if(root == nil){
		root = table(le32(r + 16));
		esize = 4;
	}
	if(root == nil){
		print("torch: acpi: no root table\n");
		return;
	}
	ntab = 0;
	for(u32 off = Hdrsize; off + esize <= le32(root + 4); off += esize){
		pa = esize == 8 ? le64(root + off) : le32(root + off);
		t = table(pa);
		if(t == nil)
			continue;
		ntab++;
		len = le32(t + 4);
		if(memcmp(t, "APIC", 4) == 0)
			madt(t, len);
		else if(memcmp(t, "FACP", 4) == 0)
			fadt(t, len);
		else if(memcmp(t, "HPET", 4) == 0 && len >= 52){
			/* a generic address at 40; only an HPET in memory (space 0) is any use */
			if(t[40] == Gasmem)
				acpi.hpetpa = le64(t + 44);
		}else if(memcmp(t, "MCFG", 4) == 0 && len >= 44 + 16){
			/* PCI Firmware Specification 3.0, 4.1.2: reserved[8], then {base[8], segment[2], first bus, last bus, reserved[4]}; the first is segment 0 */
			acpi.ecam = le64(t + 44);
			acpi.busfirst = t[54];
			acpi.buslast = t[55];
		}
	}
	print("torch: acpi %d: %d tables, %d cpus, %d ioapics, hpet %#llx, ecam %#llx, reset %s\n",
		rev, ntab, acpi.ncpu, acpi.nioapic, acpi.hpetpa, acpi.ecam,
		!acpi.hasreset ? "none" : acpi.reset.space == Gasio ? "port" : acpi.reset.space == Gasmem ? "memory" : "pci");
}

/* write the FADT's reset value to its reset register (4.8.3.6, "Reset Register"): returns if that didn't do it */
void
acpireset(void)
{
	uchar *p;
	u64 a;

	if(!acpi.hasreset)
		return;
	a = acpi.reset.addr;
	switch(acpi.reset.space){
	case Gasio:
		outb(a, acpi.resetval);
		break;
	case Gasmem:
		p = vmap(a, 1);
		if(p != nil)
			*(volatile uchar*)p = acpi.resetval;
		break;
	case Gaspci:
		/* bus 0 only: the device is in bits 32 up, the function in bits 16 up, the offset below */
		outl(0xcf8, 1U<<31 | (a >> 32 & 0x1f) << 11 | (a >> 16 & 7) << 8 | (a & 0xfc));
		outb(0xcfc + (a & 3), acpi.resetval);
		break;
	}
	for(int i = 0; i < 100000; i++)
		pause();
}
