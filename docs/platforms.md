# Torch: platforms and drivers

Which machines Torch runs on, how it boots on each, how it finds the hardware, and which drivers it needs in what
order. Getting it onto the real laptop and phone is [bringup.md](bringup.md); building and the VM command lines are
[build.md](build.md).

## Tiers

| Tier | Platform | Role |
|-|-|-|
| 1 | QEMU `q35`, x86-64, BIOS (SeaBIOS) and UEFI (OVMF) | Where everything is developed and every test runs (D16) |
| 1 | VirtualBox, x86-64, BIOS and EFI, ICH9 chipset | Every hardware milestone is checked here: a second, more PC-like machine |
| 2 | x86-64 laptops and PCs | The old laptop first, then whatever else is around |
| 2 | QEMU `virt`, AArch64, UEFI (EDK2) | The second architecture, all tests passing as on x86-64 |
| 3 | An Android phone with an unlockable boot loader | Booted from RAM with `fastboot boot`; the goal is a working console, then input, then Lantern |
| 3 | Raspberry Pi 4 (optional) | Real AArch64 hardware with a UART and public documentation, as a step before the phone |
| Later | QEMU `virt`, RISC-V 64 | A third architecture, once two are done (D1) |

## What Torch needs from a CPU

**x86-64**: long mode, SSE2 (both part of every x86-64 CPU), the local APIC, and the `syscall` instruction (on every
64-bit Intel and AMD CPU). Used when present: NX, SMEP and SMAP (user memory can't be executed or touched by the kernel
by accident; `validaddr` copies open a window with `stac`/`clac`), PCID, x2APIC, invariant TSC, `rdrand` (mixed into
`/dev/random`), XSAVE. So the oldest machine is a 2004–2006 64-bit Athlon 64 or Core 2; a 32-bit-only CPU can't run
Torch (D1).

**AArch64**: ARMv8.0-A, 4 KB pages, 48-bit virtual addresses (or 39, on CPUs that offer only that; the layout shrinks to
fit), EL1 for the kernel (dropping from EL2 if entered there), the generic timer, a GICv2 or GICv3, PSCI for starting
CPUs and powering off where the firmware has it.

**Memory**: at least 128 MB; comfortable from 512 MB. Tested up to 16 GB.

## Boot

Two ways in, one `Bootinfo` out (D3):

```c
struct Bootinfo {
	Memrange *mem;  int nmem;        /* usable, reserved, ACPI, the loader's own (reclaimable) */
	uintptr  hhdm;                   /* the direct map's offset: must be KZERO */
	u64      kpa;                    /* where the kernel image is in physical memory */
	Fbinfo   fb;                     /* address, width, height, stride, format; or none */
	uintptr  rsdp;                   /* ACPI, or 0 */
	uintptr  dtb;                    /* the device tree, or 0 */
	Module   *mods; int nmods;       /* root.tar, at least */
	char     *cmdline;
	vlong    boottime;               /* seconds since 1970 if the loader knows */
	Cpuinfo  *cpus; int ncpus;       /* CPUs the loader can start, and how */
};
```

### Limine (x86-64 BIOS and UEFI, AArch64 UEFI)

The kernel is an ELF64 executable linked in the top 2 GB, with Limine protocol requests in a section the loader scans:
the memory map, the direct map, the framebuffer, the RSDP or device tree, CPUs (Limine starts each at a function of the
kernel's, with its own stack), modules (`root.tar`), the command line, and the boot time. `limine.conf` on the boot
medium names them:

```
timeout: 3

/Torch
    protocol: limine
    path: boot():/boot/torch
    module_path: boot():/boot/root.tar
    cmdline: root=rom

/Torch (installed)
    protocol: limine
    path: boot():/boot/torch
    module_path: boot():/boot/root.tar
    cmdline: root=hearth:5b2f...
```

(Key names follow the Limine version pinned in `third_party/limine/`; its `CONFIG.md` is the reference when they move.)

**Its BIOS boot sector is mended** by the build (`limine_mend()` in `tools/mkimage.py`, for the images, the ISO and the
copy `inst` installs). It asks the BIOS for the drive's sector size (INT 13h AH=48h) with the byte count it's about to
read in CX, and at least one BIOS (HP Pavilion dv6-6c35dx, Insyde F.1B, for its SATA disk, not for USB) gives CX back
as 0: it then reads 65,536 sectors over stage 2 and jumps into them, a black screen and a reset. Limine 12.12.0 has the
same code, so a newer Limine must be mended too: the build stops if the boot sector isn't the one it knows.

On AArch64 Limine (`BOOTAA64.EFI`, UEFI alone) differs in three ways the kernel has to meet. It puts the direct map at
`0xFFFF_0000_0000_0000`, the bottom of `TTBR1_EL1`'s half, so that's `KZERO` there ([kernel.md](kernel.md)). It enters
the kernel, and each CPU it starts, at EL1 on `SP_EL0`, with `SP_EL1` whatever firmware left: `_start` and `apentry`
(`arm64/entry.S`) make the loader's stack `SP_EL1`'s, which every trap at EL1 is taken on. And that stack is in its
identity map, in `TTBR0_EL1`'s half, which is left until the CPU is on a stack of the kernel's. The device tree is
EDK2's, which hands one on only when there's no ACPI for it to (QEMU's `virt` with `acpi=off`); the kernel reads it in
place (`dtb.c`), before there's memory, since the console's UART is found in it.

The same files make a hybrid ISO that boots by BIOS and UEFI from a CD image in a VM or `dd`'d to a USB stick, and a
raw disk image with an ESP ([build.md](build.md)). Secure Boot must be off: Limine and Torch aren't signed.

### The Linux arm64 boot protocol (phones, and any boot loader that boots Linux)

Android boot loaders load a Linux kernel image and a device tree, so Torch's AArch64 kernel also starts with the 64-byte
Linux `Image` header (`code0` a branch to the entry, the image size, the flags saying 4 KB pages and anywhere in
memory, and the magic `ARM\x64`). The loader jumps to it with the MMU and data cache off, `x0` the device tree's physical
address, at EL1 or EL2. The entry code:

1. Drops to EL1 if at EL2 (setting `HCR_EL2` and the timer access bits), cleans and invalidates as the protocol requires.
2. Builds page tables for the kernel image (at the link address) and a direct map of the memory the device tree lists,
   then turns the MMU on and jumps to the high address.
3. Fills `Bootinfo` from the device tree: memory and reserved regions (the boot loader's splash buffer among them),
   `/chosen` (`bootargs` as the command line; `linux,initrd-start` and `-end`, where the loader put the ramdisk, which
   for Torch is `root.tar`), the `simple-framebuffer` node if there is one.

As built (`arm64/head.S`, `arm64/boot-linux.c`): steps 1 and 2 are in assembly with the MMU off, mapping only the image
(at its link address, and where it is, for the moment the MMU comes on) and the device tree, in 2 MB blocks; step 3 is
C, which adds the direct map of the memory the tree lists. A `no-map` reserved region is left out of the memory map
altogether. Other CPUs are started by PSCI's `CPU_ON` at `linuxapentry`. QEMU's `-kernel` is the way it's tested
(`boot_linux`, entered at EL2 too). PCI's memory BARs, which on this path no firmware has placed, the kernel places
itself (`port/pci.c`'s `pciplace`) in the host bridge's windows from its `ranges`, on the first bus only, and not I/O
BARs (`boot_linux_pci`). Not done: bridges' windows, and the `spin-table` enable method of older phones.

On Android the kernel and `root.tar` are packed into a boot image with `mkbootimg` (the kernel, the ramdisk, the device
tree, the command line, the header version the phone's loader expects) and started with `fastboot boot`, which loads it
into RAM without writing anything to the phone's storage ([bringup.md](bringup.md)).

## Finding the hardware

### x86-64: ACPI tables and PCI

Torch reads ACPI's **static tables** itself: the RSDP, the XSDT, the **MADT** (CPUs, IOAPICs, interrupt overrides), the
**HPET** table, the **MCFG** (PCI Express configuration space, memory-mapped), the **FADT** (the reset register, whether
there's an i8042, which CMOS register holds the century). That's enough to boot, use every CPU, and find every PCI device.

Everything else in ACPI is **AML**, bytecode in the DSDT and SSDTs: turning the machine off (`\_S5`), the battery, the AC
adapter, the lid, the backlight, thermal zones, sleep, and the routing of PCI's legacy interrupt lines (`_PRT`). **uACPI**
(MIT-licensed, written to be embedded in hobby kernels; `third_party/uacpi`) runs it: `x86_64/uacpi.c` is the kernel it asks for, and
`x86_64/aml.c` what Torch asks of it. It's started as PCI is (`pciarchinit`), before there are processes, so that drivers can have their
lines; what interrupts put off is done later by a kernel process, `acpi`. The **embedded controller**, which a laptop's battery is
read through, isn't uACPI's: `aml.c` drives it. AML is slow, and firmware that waits for something that isn't coming is given up on after 10 seconds, so it isn't
run holding the big lock. Devices' memory is reached by `eax`, as AMD's CPUs want where that's PCI's configuration space.

| Need | How | With `acpi=off` on the command line, or no such thing in the firmware |
|-|-|-|
| PCI interrupts | MSI and MSI-X, which every PCI Express device and most PCI 2.3+ devices have; else INTx, by `_PRT` | Polling, for a device with neither of the first two |
| Reboot | The FADT reset register, then the keyboard controller's reset line, then a triple fault | The same |
| Power off | `\_S5`, by `off` written to `/dev/power`, the power button, or the end of process 1 (in QEMU, by its exit device first) | The disks are written and Torch says it's safe to switch off |
| Battery, adapter, lid | `/dev/power` (platform(3)): `_BIF`, `_BST`, `_PSR`, `_LID`, asked as it's read | Nothing |
| Backlight | `/dev/backlight`: the panel with `_BCL` and `_BCM` whose graphics adapter is there (firmware describes those of every model it's for); set to 100 at start, since `_BQC` can say what firmware kept rather than the panel until a `_BCM` (HP's did) | `none` |

Sleep and thermal zones aren't done. Two things of the CPU's that are firmware's to set are checked at boot: the MTRRs, which are to be the
same on every CPU (`mtrr.c` makes them the first's), and AMD family 12h's erratum 665, in division (`arch.c`).

The FADT's flag for "there is an 8042" is believed when the table is new enough to have it (revision 3): where
it says no, the i8042 driver isn't started (`i8042=force` on the command line starts it anyway). The keyboard is
not reset by the driver, only asked to scan: firmware has reset it, laptops' embedded controllers can take a reset
badly, and VirtualBox's keyboard acknowledges one and never reports its self-test. The mouse is reset, as its
protocol needs.

**PCI**: configuration space through ECAM (from the MCFG) or, on machines without it, the legacy `0xCF8`/`0xCFC` ports
(`pci=legacy` uses the ports anyway). The functions are found once at boot by walking from bus 0 through the bridges;
ECAM is mapped a bus at a time, as the walk reaches one. Reaching configuration space is the architecture's
(`kernel/x86_64/pci.c`, behind `pcicfgr`/`pcicfgw` in `archfns.h`); the walk, the BARs and MSI are portable
(`kernel/port/pci.c`), since AArch64's ECAM is walked the same way. Each function found is offered to the
drivers the architecture is built with (`pcidrivers`, a probe function each, which looks at the vendor and device
or the class) until one takes it, and `#P/pci` lists them all with what drove each; `debug=pci` prints
the same lines at boot, and `pci` (pci(1)) lists them without the windows the firmware placed:

```
% cat /dev/pci
0.2.0 03.00.00 1234/1111  bar0 fd000000 16M  fb
0.3.0 02.00.00 8086/100e  irq msi  bar0 feb80000 128K  ether0
0.31.2 01.06.01 8086/2922  irq msi  bar5 febd1000 4K  sdC
```

### AArch64: the device tree

Every AArch64 target here has a device tree (QEMU `virt` builds one; phones' loaders pass one). Drivers match its
nodes' `compatible` strings; the tree gives their registers, interrupts (through the GIC's bindings), clocks and power
domains. For PCI on QEMU `virt`, the tree names the ECAM window, and enumeration is as on x86-64.

Real phones need **clocks, regulators and power domains** turned on in the right order before most devices work, and
the boot loader has only done that for what it used (the display, sometimes the UART). Torch drives only what the boot
loader left running, or what a mainline Linux device tree documents completely ([bringup.md](bringup.md)).

## Interrupts and timers

| | x86-64 | AArch64 |
|-|-|-|
| Controller | Local APIC per CPU (xAPIC or x2APIC); IOAPICs for legacy lines; MSI/MSI-X to the local APICs directly. The 8259 PICs are masked at boot | GICv2 or GICv3 (distributor, redistributors, CPU interface); MSIs through the GICv3's ITS, as LPIs, or a GICv2m frame, as SPIs |
| Tick and timers | The local APIC timer, calibrated against the HPET or PIT | The generic timer (`CNTV`) |
| Clock | TSC (invariant, on real hardware, and watched against the HPET) or HPET ([kernel.md](kernel.md), "Time") | `CNTVCT_EL0` |
| Wall time at boot | CMOS RTC | The loader's time, else the device tree's RTC (PL031 on QEMU); otherwise `timesync` |
| Starting CPUs | Limine starts them, and each spins until it's sent into the kernel (`cpus=N` limits how many; the rest are halted); Torch's own INIT-SIPI later only if needed | Limine, or PSCI `CPU_ON` |

## Drivers

The order is the order of need: first what QEMU and VirtualBox present, then what the laptop presents, then the phone.
"N" numbers are milestones in [roadmap.md](roadmap.md).

| Driver | QEMU | VirtualBox | Old laptop | Phone | Milestone | Size (estimate) |
|-|-|-|-|-|-|-|
| 16550 UART (COM1, COM2) | ✓ | ✓ | rarely | | N0 | 300 |
| Framebuffer (GOP/VESA via the loader) | ✓ | ✓ | ✓ | splash | N0 | 300 |
| i8042 PS/2 keyboard and mouse | ✓ | ✓ | ✓ (and touchpad as a mouse) | | N2 | 600 |
| virtio core (PCI and MMIO transports) | ✓ | | | | N5 | 500 |
| virtio-blk | ✓ | | | | N5 | 300 |
| AHCI | ✓ (`q35`: the boot disk) | ✓ | ✓ | | N5 | 1,000 |
| IDE (legacy) | ✓ | ✓ (PIIX) | if set to IDE mode (ours is AHCI) | | When a machine needs it | 600 |
| NVMe | ✓ | ✓ | newer ones (not ours) | | When a machine needs it | 900 |
| virtio-net | ✓ | ✓ (optional) | | | N7 | 400 |
| Intel e1000 (8254x), by INTx | ✓ | ✓ (default) | | | N7 | 800 |
| Intel e1000e (8257x and later) | ✓ | | often (not ours) | | When a machine needs it | +400 |
| Realtek RTL8169/8111 (tested by its relative, the RTL8139C+) | ✓ (`rtl8139`) | | ✓ (ours: RTL8168evl) | | N10 | 800 |
| xHCI (USB 3) | ✓ | ✓ | newer ones (ours: its USB 3 ports) | (gadget is different) | N9 | 2,500 |
| EHCI (USB 2) | ✓ | ✓ | ✓ (ours: its right ports) | | N10 | 1,500 |
| OHCI (USB 1, EHCI's companion on AMD's chipsets) | ✓ | ✓ | ✓ (ours: the same ports) | | N10 | 900 |
| USB HID, mass storage, CDC Ethernet, hubs (user mode) | ✓ | ✓ (no Ethernet: it has none) | ✓ | | N9 | 2,000 together |
| virtio-gpu | ✓ | | | | N8 | 600 |
| Bochs/VirtualBox VGA (mode setting) | ✓ (`-vga std`) | ✓ (VMSVGA, by the VGA it has too; BIOS and EFI) | | | N8 | 200 |
| virtio-input (tablet, mouse, keyboard) | ✓ | | | | N8 | 200 |
| Intel HD Audio | ✓ | ✓ | ✓ | | N13 | 1,500 |
| AC'97 (a PC's: its registers are I/O ports) | ✓ | ✓ | ✓ older ones | | N13 | 500 |
| virtio-sound | ✓ | | | | N13 | 400 |
| uACPI glue (power, battery, lid, `_PRT`) | ✓ | ✓ | ✓ | | N10 | 800 + the library |
| PL011 UART, GIC (v2 and v3), generic timer, PL031 RTC | ✓ (`virt`) | | | GIC, timer | N11 | 1,500 |
| simple-framebuffer | ✓ | | | ✓ | N11 | 100 |
| Phone: buttons, touch, USB gadget | | | | ✓ | N12 | device-specific |

Each driver lives in one file in `kernel/drivers/` where it can (USB class drivers in `cmd/usb/`), implements its
subsystem's interface (the `#S` unit interface, the `#l` Ethernet interface, the `#v` framebuffer interface, the `#A`
audio interface), and has a manual page in section 3.

### USB

The host controller drivers (xHCI, EHCI, OHCI; UHCI only if a target needs it) are in the kernel, each an `Hci` of
functions (`include/usb.h`): give a device an address, open an endpoint, do one transfer. `port/usb/usb.c` finds out what a device is
(its descriptors, kept whole) and keeps its configuration's endpoints; `port/usb/devusb.c` serves `#u`: each device as a directory with
its descriptors, a `ctl` for its configuration, `ep0` for control transfers and a file for each other endpoint, a transfer to a
read or a write (usb(3)). What devices say is parsed by `port/usb/desc.c` and nothing else in the kernel; libusb has the same code, and
the host's `usbtest` damages it.

The **class drivers are programs** (Plan 9's design): `usb/start` (usb(4)) waits for devices and runs what `/lib/usbdb` says
drives each. A bad USB device crashes a program, not the kernel. A driver joins the rest of the system by a file whose
writer is the device:

| Program | Drives | Its file |
|-|-|-|
| `usb/kb` | Keyboards, in the boot protocol | `#c/kbdin`: lines as `kbd`'s, `d a`, `u a`. What a writer left down is let go of when it closes the file |
| `usb/mouse` | Mice and tablets, by their report descriptors | `#m/mousein`: `m dx dy buttons wheel`, `a x y max buttons wheel` |
| `usb/disk` | Disks: Bulk-Only Transport, SCSI | `#S/sdctl`: `attach sdU0 file` makes a disk of a file, here one `usb/disk` serves by 9P ([storage.md](storage.md)) |
| `usb/ether` | ECM and NCM network adapters | `#l/nic`: opened and given a name and an address, it's the card's side of `etherU0` ([network.md](network.md)) |
| `usb/hub` | USB 2.0 hubs | The hub's own `ctl`: `reset port`, for the kernel to reset it and find what's there, and `detach port` |

A device's number in `#u` is never used again, so a program that kept a file of one that's been unplugged finds it gone, never
another. An unplugged device's transfers end with `i/o on hungup channel`, its `wait` file's read returns, its drivers
exit, and what they served goes with them; `#l`'s interface stays, with no link, since `#I` may be using it, and
the next adapter takes it up. `tools/usbsoak.py` plugs and unplugs at random while programs use what's there.

xHCI (`drivers/xhci.c`): one transfer is under way on an endpoint at a time; a ring and a context page are committed for each, and a
failed or cancelled transfer is got past by Reset or Stop Endpoint and Set TR Dequeue Pointer. The controller is taken from the
firmware, reset, and runs on MSI or MSI-X (polled on the tick without). Not done: isochronous endpoints, streams, power management
of links, SuperSpeed hubs (what's behind one falls back to high speed), and Intel's switching of ports from EHCI (the laptop is AMD's: when a machine needs it).

EHCI (`drivers/ehci.c`) is USB 2's: high speed devices, and slower ones behind a high speed hub. A slower one in a port of its own is handed
to the port's companion, which on AMD's chipsets is an OHCI (`drivers/ohci.c`) and on Intel's older ones a UHCI, not driven. Both are lists in
memory that the controller goes round, so an endpoint's place in one is taken away, and the controller waited for, before
what it has is touched. OHCI reaches memory below 4 GB alone and EHCI may, so what they use is there
(`pagealloclow`) and data is copied to and from it. Not done: isochronous endpoints (AMD's, and xHCI 0.96, have workarounds that matter then).

Every device answers at address 0 till it's given its own, and only xHCI can tell two apart meanwhile. So from a port's reset till then a
lock of the controller's is held (`resetl`); which is why a hub's ports are reset by the kernel, not by `usb/hub`.

Modern laptops' keyboards are still i8042 (PS/2) underneath, so the console works before USB; a desktop with only a USB
keyboard needs N9 for input (until then, the firmware's "legacy USB" emulation of a PS/2 keyboard often works, and the
i8042 driver takes it).

## VM configurations

The machines tests run on, chosen to match what real PCs have:

| | QEMU (default) | VirtualBox (default) |
|-|-|-|
| Chipset | `q35` | ICH9 |
| Firmware | SeaBIOS and OVMF, each tested | BIOS and EFI, each tested |
| CPUs, memory | 4, 1 GB (tests also at 1 CPU, 128 MB) | 2, 1 GB |
| Disk | virtio-blk; AHCI in the hardware runs | AHCI (SATA) |
| Network | virtio-net, user networking; e1000 in the hardware runs | Intel PRO/1000 MT Desktop (82540EM), NAT |
| Display | `-vga std` (Bochs) | VMSVGA |
| Serial | COM1 to the test harness | COM1 to a file |
| Input | PS/2; `usb-tablet` and `usb-kbd` on xHCI from N9 | PS/2 |
| Audio | `intel-hda` with `hda-duplex`, `AC97` or `virtio-sound-pci`, where a case asks (`audio:`), recorded by QEMU's `wav` backend | HDA or AC'97, where a case asks, played to nothing |

The full command lines are in [build.md](build.md).
