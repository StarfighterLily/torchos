# Torch: bring-up on real hardware

How Torch gets from virtual machines onto the old laptop and the Android phone, without risking what's already on
them. Platform support is in [platforms.md](platforms.md); the milestones are N10 (laptop) and N12 (phone) in
[roadmap.md](roadmap.md). Nothing here starts until the same build passes its tests in QEMU and VirtualBox.

## Ground rules

1. **Nothing is installed on the internal disk** of the laptop or written to the phone's storage until Torch has run
   on that machine from removable or RAM boot for a long while. The laptop boots Torch from a USB stick; the phone
   boots it with `fastboot boot`, which loads it into RAM and writes nothing.
2. **Disks are read-only in Torch until made writable** ([storage.md](storage.md), "Write protection"), and the live
   image never makes the internal disk writable. A bug in Hearth or a mistyped command can't reach it.
3. **Back up first anyway.** Firmware settings get changed (Secure Boot, boot order), and phone boot loaders get
   unlocked, which on most phones **erases everything on the phone**.
4. **Record every firmware setting** before changing it (a photo of each screen), so it can be put back.
5. **Change one thing at a time.** Each attempt notes the build (`git describe`), the command line, and what was seen.
   `docs/hw/<machine>.md` keeps that log per machine.

## The laptop

### Find out what it is

Done for the owner's: [hw/laptop.md](hw/laptop.md). For another, before anything else, fill in `docs/hw/<machine>.md` with the answers. From Windows on it:

| Question | How | Why it matters |
|-|-|-|
| Is the CPU 64-bit? | `wmic cpu get name,addresswidth,datawidth` (64 means yes), or look up the model | Torch is 64-bit only (D1). A 32-bit Atom or Core Duo ends the plan for that laptop |
| BIOS or UEFI? | `msinfo32`, "BIOS Mode": Legacy or UEFI | Both work; it decides which Limine path is tested first |
| Secure Boot? | `msinfo32`, "Secure Boot State" | Must be off for Torch (not signed) |
| Disk controller and mode | Device Manager, "Storage controllers"; in the firmware setup, SATA mode (AHCI, IDE, RAID) | AHCI and NVMe are N5/N10; IDE mode works through the legacy driver; Intel RST "RAID" mode hides the disk (that's why the internal disk is left alone) |
| Network chip | Device Manager, "Network adapters", Properties, Details, "Hardware Ids" (`PCI\VEN_8086&DEV_10EA...`) | Intel or Realtek wired is N10; Wi-Fi isn't supported (D15): plan on the cable, or a USB Ethernet adapter (CDC-ECM/NCM, or a supported Realtek one) |
| Keyboard and touchpad | Device Manager: "PS/2" in the names means i8042; "HID-compliant touch pad" on "I2C HID" means I²C | i8042 works from N2; I²C touchpads don't (use a USB mouse) |
| USB controllers | Device Manager, "Universal Serial Bus controllers": "eXtensible" is xHCI, "Enhanced" is EHCI | Which USB driver the stick and a USB mouse need |
| Graphics | Device Manager, "Display adapters"; the panel's resolution | Torch uses the firmware's framebuffer (D12); the resolution is the firmware's choice |
| Memory | `systeminfo` | 1 GB or more is comfortable |

A Linux live USB gives the same faster (`lspci -nn`, `lsusb`, `sudo dmidecode -t system`, `cat
/sys/firmware/efi/fw_platform_size`), and once Torch's live image boots far enough, it's its own survey:
`cat /dev/pci` and `cat /dev/drivers` list every device and which have no driver.

### Make the stick

`make ARCH=x86_64 iso` makes `build/x86_64/torch.iso`, which boots by BIOS and UEFI. Write it to a USB stick whole:
with Rufus in "DD image" mode on Windows, or `dd if=torch.iso of=/dev/sdX bs=4M` on Linux. The stick's previous
contents are lost. The ISO's command line is `root=rom`, the live system: nothing on any disk is touched.

### First boots

In the firmware setup: Secure Boot off; in BIOS machines, USB boot on; leave SATA mode alone. Then pick the stick from
the one-time boot menu (often F12, F9, Esc or F2 at power-on).

Each boot stage prints a line as it ends, on the screen (and the serial line, which laptops rarely have), so a
hang shows about where, and with `debug=step` each is named before it begins:

```
torch: boot limine uefi
torch: memory 3.8 GB in 14 ranges
torch: paging
torch: acpi madt 2 cpus, hpet, mcfg
torch: clock 2394 MHz tsc invariant
torch: pci 23 functions
torch: devices
torch: cpus 2
torch: init
```

| Symptom | Likely cause | Next step |
|-|-|-|
| Limine's menu never appears | Boot mode or Secure Boot | Check both; try the other of BIOS/UEFI if the firmware has both |
| Limine's menu, then a black screen | The kernel faulted before the console, or the framebuffer format is new to it | Boot with `debug=early`: the kernel paints a coloured bar at each step (`step` in `port/main.c`), whatever the screen's format, so the last bar shows how far it got |
| Stops at a step | That step's code, on this hardware | Boot with `debug=step` (waits for a key after each step) and take a photo of the screen |
| Reboots by itself | A triple fault (x86's answer to a fault with no handler) | `debug=early`; then `lastlog` (below) |
| Panic message | The panic screen shows registers, a backtrace with names, and the last `kmesg` lines | Photograph it; it's also in `lastlog` |
| No keyboard | A USB-only keyboard without the firmware's PS/2 emulation | Turn on "Legacy USB support" in the firmware; a USB keyboard works once `usb/start` runs |
| Boots, but no disk or network | No driver yet for that controller | `cat /dev/pci` and `cat /dev/drivers` say which, by vendor and device ID |

### Getting logs off a machine with no serial port

- **On screen**: the console, and `debug=step`.
- **`lastlog`**: the kernel keeps `kmesg` in a fixed range of RAM, and on boot checks that range for the previous
  boot's log (a magic number and a checksum say whether it survived). After a panic or a hang, a warm reset (Ctrl+Alt+Del
  where it still works, or the reset the panic does with `panic=reboot`) and a boot of the stick give
  `/dev/kmesg.last`. Most PCs keep RAM through a warm reset; a power cycle loses it.
- **`netlog`**: once a network driver works, `netlog=192.168.1.10!6666` on the command line sends every `kmesg` line as a
  UDP datagram to that address; `tools/netlog.py` on the PC prints them. This is the main channel once N7's drivers
  cover the laptop's network chip.
- **Saving to the stick**: the live system can copy `kmesg.last` and anything else to the stick's FAT partition with
  `fatfs` (the ISO has one, holding the ESP's files), to read on the PC.

### Laptop milestone (N10) is done when

- It boots from the stick by its firmware's native mode (and by the other, if it has both), on all its CPUs.
- The keyboard and touchpad (or a USB mouse) work in the console and in Lantern, at the panel's resolution.
- Torch reads the internal disk's partition table and never writes it.
- The wired network gets an address by DHCP; `hget` fetches a page. (`pair` with a VM is N13's, where `pair` is built;
  `import` of a VM's files is worth a try on the laptop meanwhile, but isn't needed for this.)
- Torch installs to a second USB stick or disk (`inst`), boots from it, survives a pulled plug with `hearthck` clean.
- With uACPI: the power button and `power off` turn it off; the battery shows in `/dev/power`; the lid is seen.
- `torture all` passes on it.

## The phone

Phones are much harder than laptops: no firmware tables describe them, every SoC needs its clocks and power turned on
in its own way, there's no serial port, and the display, touch screen and USB are each vendor hardware. The plan is to go
as far as the hardware allows, in small steps, each one proving something.

### Choosing and checking the phone

Fill in `docs/hw/phone.md`:

| Question | How | Why |
|-|-|-|
| Model, SoC | Settings, About; then the SoC from a spec site | Qualcomm phones are the best documented outside their makers |
| Can the boot loader be unlocked? | Settings, Developer options, "OEM unlocking"; some carriers and makers forbid it | Without unlocking, nothing but signed images boots: no Torch |
| Is it supported by **mainline Linux**? | The postmarketOS wiki's page for the model: "mainline" means a complete upstream device tree | A mainline device tree documents every device and its clocks, regulators and interrupts; it turns the phone from a black box into something Torch can drive |
| Does `fastboot boot` work on it? | Some recent phones refuse it (they only flash) | Without it, testing means flashing a boot partition: possible (keep the original), but slower and riskier |
| Boot image header version | Unpack the stock `boot.img` (`unpack_bootimg` from Android's tools) | `mkbootimg` must build what this loader expects: the header version, page size, base and offsets, and where the device tree goes |

**Unlocking erases the phone.** Do it before anything else, once, after backing up, and expect the phone to warn at
every boot from then on.

### Steps on the phone

Each step is a boot with `fastboot boot build/arm64/torch-phone.img`. If something goes wrong, holding the power button
reboots into Android as before.

| Step | Proves | How it's seen |
|-|-|-|
| 1. Torch runs | The image header, the load address, the entry | The kernel's first act is a PSCI `SYSTEM_RESET` after 5 seconds: the phone reboots instead of hanging. A reboot after 5 seconds means Torch's code ran |
| 2. The screen | Torch can draw | The kernel fills the boot loader's splash framebuffer (from the device tree's reserved memory or `simple-framebuffer` node) with a colour per boot stage |
| 3. The console | Memory, page tables, the device tree, the GIC, the timer | The text console on the phone's screen, with the boot stages, then process 1 and rc's motd (nothing to type with yet) |
| 4. The watchdog | It stays up | Some boot loaders leave a hardware watchdog running that resets the phone after a minute; Torch feeds it (a driver per SoC family, from the device tree) |
| 5. Logs | Debugging without a screen | `lastlog` as on the laptop, in a RAM range the device tree reserves (ramoops' region, where the phone has one); the next boot shows the last one |
| 6. Buttons | Input, of a sort | Volume and power keys, usually GPIO or the PMIC; volume up/down and power as up/down/enter on a menu of commands |
| 7. USB gadget | A connection to the PC | The phone's USB controller (usually DesignWare DWC3) in device mode, as a CDC-ACM serial port and then CDC-NCM Ethernet: a terminal and the network to the laptop. The hardest step: the controller, its PHY and its clocks |
| 8. Touch | Real input | The touchscreen controller on I²C or SPI, from the mainline device tree; touches into `#m/touch` |
| 9. Lantern | The phone as a Torch machine | Lantern's touch mode ([graphics.md](graphics.md)) |
| 10. One system | The point of it all | `pair` with the laptop over USB networking; `carry phone` from the laptop; the phone's Ash snapshots on the laptop |

Steps 1 to 5 are expected to work on any unlockable phone. Steps 6 to 8 depend on the phone being documented, which is
what mainline support means. If the chosen phone stalls at 7 or 8, the options are a better-documented phone (one
postmarketOS lists as mainline with USB and touch working), or a Raspberry Pi 4 with a touch display, which has a
UART, public documentation, and USB host ports for a keyboard.

### Phone milestone (N12) is done when

Steps 1 to 5 work, and as many of 6 to 10 as the phone allows, each recorded in `docs/hw/phone.md` with what blocked
the next.

## Risks

| Risk | Mitigation |
|-|-|
| A Torch bug writes the laptop's internal disk | Disks read-only until made writable; the live system never does; install only to removable disks at first |
| Firmware settings lost or changed for good | Photograph them before changing; Torch writes no firmware variables (no `efibootmgr`-style changes in `inst`) |
| The laptop is 32-bit only | Found in the first check; then a different machine |
| The phone's boot loader can't be unlocked, or `fastboot boot` is refused | Found before unlocking; choose another phone, or a Raspberry Pi |
| The phone is soft-bricked | `fastboot boot` writes nothing; the stock `boot.img` is kept; flashing only with a tested way back |
| Hardware damage | Torch doesn't touch voltages, fans or charging settings it doesn't understand; on phones, the charger and PMIC are left as the boot loader set them; laptops' fans stay under the firmware's (ACPI) control |
| Overheating on a laptop with no thermal driver | The firmware controls the fans without the OS on most laptops; `torture` runs first in short bursts while the case temperature is checked by hand |
