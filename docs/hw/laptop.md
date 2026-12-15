# The laptop: HP Pavilion dv6-6c35dx

The machine N10 is for ([bringup.md](../bringup.md)). Surveyed 2026-12-01 from Debian 13 (Linux 6.12) on it. The raw survey (`lspci`,
`dmesg`, ACPI's tables and the rest) is in `/hw/laptop` of the owner's tree, which git ignores: it has MAC addresses and
serial numbers, and the DSDT is HP's. What Linux said is fact; what is inferred from it says so.

## What it is

| | |
|-|-|
| Firmware | HP (Insyde) F.1B, 2012-10-24, SMBIOS 2.7, board 1805. **Debian boots by BIOS** (no `/sys/firmware/efi`, an MBR disk), and Torch is to first. SMBIOS says UEFI is supported too, but the setup screen has no setting for it, nor for Secure Boot: BIOS is its native mode, and the only one unless its boot menu (F9) offers an EFI entry. Sold with Windows 7 |
| CPU | AMD A8-3520M (family 12h, model 1, "Llano"): 4 CPUs, APIC ids 0 to 3, no threads. SSE2, SSE3, SSE4a, `popcnt`, NX, 1 GB pages. **Not there**: SSSE3, SSE4.1, AVX, `xsave`, `rdrand`, SMEP, SMAP, x2APIC, an IOMMU |
| Clock | TSC invariant, 1597 MHz; the local APIC's timer runs in every idle state; HPET at `fed00000`, **32 bits wide**, 14.318 MHz (wraps in 300 s). The CMOS clock keeps UTC |
| Memory | 6 GB, 512 MB of it the GPU's: usable 3.0 GB below `bfa3f000` and 2.5 GB from `1_0000_0000` to `1_9f00_0000` |
| Interrupts | One IOAPIC (id 4, `fec00000`, lines 0 to 23, AMD's). Overrides: ISA 0 is line 2; ACPI's 9 is level, active low. Its NMI is LINT1 |
| PCI | ECAM at `f8000000`, **buses 0 to 3f only** |
| Graphics | Radeon HD 6620G (1002:9641); the panel is 1366x768 |
| Internal disk | 74.5 GB Seagate ST98823AS, not the one it was sold with: MBR, Debian's ext4 on partition 1. The owner needs nothing on it (2026-12-01), nor on the SanDisk stick; Torch still doesn't write it ([bringup.md](../bringup.md), ground rules) |
| Battery | Worn to 7.4 Wh of 55: some minutes. The power is to be in when a disk is being written, except to test that |

## Devices

Addresses are as `lspci` has them, in hexadecimal; Torch's are decimal (`0.11.0` here is its `0.17.0`).

| Address | Id | What | Interrupt (Linux) | Torch |
|-|-|-|-|-|
| 0.1.0 | 1002:9641 | Display | MSI | The firmware's framebuffer (D12) |
| 0.1.1 | 1002:1714 | HDA (HDMI) | MSI | Passed over by `drivers/hda.c`: its codec has no analog output |
| 0.4.0 0.5.0 0.6.0 | 1022:1709 170a 170b | Bridges to buses 1, 2, 3 | MSI | Walked |
| 0.10.0 0.10.1 | 1022:7812 | xHCI 0.96, rev 03, two of them: 2 ports at each speed, 8 vectors | MSI-X | `drivers/xhci.c`, by class |
| 0.11.0 | 1022:7804 | AHCI 1.3, ports 0 (disk) and 2 (DVD, ATAPI), both 1.5 Gb/s | MSI | `drivers/ahci.c`, by class; the DVD is passed over |
| 0.12.0 0.13.0 | 1022:7807 | OHCI, rev 11, 5 ports each | Line 18, pin A | `drivers/ohci.c`, by class |
| 0.12.2 0.13.2 | 1022:7808 | EHCI 1.0, rev 11, 5 ports each, the OHCIs' partners | Line 17, pin B | `drivers/ehci.c`, by class |
| 0.14.0 | 1022:780b | SMBus | | Nothing |
| 0.14.1 | 1022:780c | IDE, with nothing on it | Line 17 | Nothing |
| 0.14.2 | 1022:780d | HDA (speakers, headphones) | Line 16 | `drivers/hda.c`, by class: `#A` (run 6) |
| 0.14.3 0.14.4 | 1022:780e 780f | LPC; PCI bridge (subtractive) to bus 4, empty | | |
| 1.0.0 | 10ec:8168 rev 06 | Ethernet: RTL8168evl (XID 2c9), its PHY an RTL8211E. Registers: BAR 2 (4 KB, memory) or BAR 0 (ports); BAR 4 has the MSI-X table | MSI-X (MSI too) | `drivers/rtl8169.c` |
| 2.0.0 | 10ec:8176 | Wi-Fi, RTL8188CE | Line 17 (MSI too) | Not supported (D15) |
| 3.0.0 3.0.1 | 10ec:5209 | Card reader; SD host | MSI; line 19 | Nothing |
| i8042 | | Keyboard (line 1), Synaptics touchpad 7.5 (line 12), as a PS/2 mouse | 1, 12 | `drivers/i8042.c` |

Bluetooth and the fingerprint reader it was sold with aren't on USB at all. The webcam (5986:02ac) is on 0.13.2.

## USB ports

| Port | A fast device | A mouse |
|-|-|-|
| Left, bottom | xHCI 0.10.1 | xHCI 0.10.1 |
| Left, top | xHCI 0.10.0 | xHCI (bus 3 the second time it was asked, after a reboot, which may number them otherwise: which of the two isn't settled, and nothing needs it) |
| Right, both | EHCI 0.12.2 | OHCI 0.12.0 |

So the two left ports needed nothing new: a stick to boot from and a second to install to, or a stick and a mouse; the keyboard
and the touchpad are PS/2. All four ports at once need EHCI and OHCI both. 0.13.0 and 0.13.2 have only the webcam.

## ACPI

FADT revision 4, XSDT. SCI 9; ACPI is turned on by writing `a0` to port `b0`; PM1a events `400`, control `404`, PM2 `800`,
timer `408`, GPE0 `420` (8 bytes), no PM1b, no GPE1; reset by writing `fb` to port `b0`; an 8042 and legacy devices; the power button is a fixed one
(a `PWRB` device is there as well); no century register in the CMOS. The embedded controller is `\_SB.PCI0.LPC0.EC`, ports `62` and `66`, GPE `16`: the
battery is reached through it. The DSDT (73 KB) and two SSDTs have `_PRT` (by `_PIC`, so it must be told of the IOAPIC), `_S5`, `_BIF` and `_BST` (no
`_BIX`), `_PSR`, `_LID`, `_BCL` and `_BCM`, `_TMP`. It asks `_OSI` for Windows up to 2012.

## What N10 had to see to

Found by reading the survey against the kernel as N9 left it. Done means written and tested where there's something to test it with: none of it has
run on this machine yet unless a run below says so.

1. **Erratum 665** (family 12h): an integer division can give a wrong answer. Linux sets bit 31 of MSR `c001_1029` (DE_CFG) on every CPU of the family
   whatever the firmware did. Done (`arch.c`): `torch: cpu: division made safe` if the firmware hadn't.
2. **The MTRRs differ between CPUs**: Linux says the firmware set only the first's, and copies them. Done (`mtrr.c`): `torch: mtrr: cpu 1's weren't the first's, and are now`;
   `debug=mtrr` prints the first's.
3. **`_PRT`, shared level lines**. Done (`aml.c`, `pcilineenable`). Run on the PC against this DSDT (below) the answers are Linux's: EHCI 17, OHCI 18, the Ethernet 16.
4. **USB from the firmware**: "USB legacy" is on. EHCI (USBLEGSUP) and OHCI (HcControl's InterruptRouting) are taken from it, as xHCI is.
5. **AMD's EHCI**: Linux keeps a dummy QH on the periodic list for this one (SB700, SB800, Hudson). `ehci.c`'s tree always has one at each place.
   Its isochronous fixes (the PLL's, and xHCI 0.96's chain bit in link TRBs) don't matter until there are isochronous endpoints.
6. **xHCI 0.96** is older than QEMU's and VirtualBox's: contexts of 32 bytes, 64-bit addresses. It works: run 1.
7. **The panel's resolution** was a worry, since BIOSes' VBE lists often lack 1366x768. This one's has it: run 1.
8. **The reset register** is the SMI port (`b0`): never to be written by anything guessing.
9. **`exit`** wrote QEMU's debug exit, port `f4`, which here is in the range ACPI gives the FPU (`f0` to `fe`). Done: only in a virtual machine.
10. **AML reaches PCI's configuration space as memory** (`_PSR` does, for AMD's ALIB): by `eax`, which AMD's CPUs want. Done (`uacpi.c`).
11. FXSAVE on this CPU (`fxsave_leak`) leaves the last x87 instruction's and operand's addresses from one process visible to the next. Minor, and not done.

Not needed here: e1000e, NVMe, IDE, UHCI, Intel's switching of ports.

The DSDT and SSDTs were run on the PC by uACPI with the hardware faked: they load with no error; the embedded controller (GPE `16`), `BAT0`, `AC__`, `LID_`, `PWRB`
and the panel (`\_SB.PCI0.VGA.LCD`, levels 0 to 100 by tens; it's described three times, and only this one's adapter is there) are found; five GPEs are
enabled, as by Linux; `_PTS(5)` runs. `_PSR` talks to AMD's power controller when the adapter's state isn't what it last saw, and waited for the faked one until it was given up on.

## The setup screen (F10 at power on, InsydeH2O)

As found, 2026-12-01, and not changed:

| Page | What's on it |
|-|-|
| Main | The time and date, model, board 1805, F.1B, 6 GB; factory OS Win7. It scrolls; the rest wasn't seen |
| Security | Administrator and power-on passwords, both clear. No Secure Boot here |
| Diagnostics | Disk self test, memory test |
| System Configuration | English; SVM support off; Fan Always On off; Action Keys Mode off (so F1 to F12 are themselves). No SATA mode |
| Boot Options (in System Configuration) | POST hotkey delay 0 s; CD-ROM boot on; floppy boot off; network boot off; Boot Order, a page of its own, not seen. No UEFI mode, no Secure Boot, no switch for USB |
| Exit | Save, discard, load defaults |

Fan Always On is there for `torture`, if it gets hot.

## Booting from a stick

A left port; power on and tap Esc at once (the hotkey delay is 0), then F9 for the boot menu, which changes no setting. An EFI entry in the
menu is worth writing down.

The Ethernet cable is in, and Linux has a link at 1000 Mb/s.

## Runs

Each: the date, the build (`git describe`), the command line, what was seen.

### 1: 2026-12-01, the first boot

Build `8f258a6` (N9's kernel), `torch.iso` on the SanDisk stick in a left port, BIOS, `root=rom`. **It came up to rc the first time**:

```
torch: boot limine bios
torch: memory 5609 MB in 30 ranges
torch: fb 1366x768 32bpp at 0xe0000000
torch: cpus 4
torch: pages 1417700 free of 1699840, page array 53120 KB, commit limit 1352164
torch: mmu 1 GB pages in the direct map
torch: lastlog 0 bytes from the boot before, kmesg at 0x100000
torch: acpi 2: 10 tables, 4 cpus, 1 ioapics, hpet 0xfed00000, ecam 0xf8000000, reset port
torch: apic 0 version 0x10
torch: ioapic at 0xfec00000, lines 0 to 23
torch: clock tsc, timed by the hpet: tsc 1597 MHz invariant, apic timer 12479300 Hz
torch: time 1796151735 from the real-time clock
torch: i8042: keyboard mouse
torch: pci 30 functions, ecam
torch: xhci0: 4 ports, 32 slots, msix
torch: xhci1: 4 ports, 32 slots, msix
torch: sdC0: ST98823AS, 156301488 sectors of 512 bytes
torch: ahci 0.17.0 port 2: not a disk
torch: cpus 4 running of 4
torch: usb 1: 0781/5581 super, xhci1 port 1
torch: sdU0: SanDisk Ultra, 60063744 sectors of 512 bytes
```

(Copied from a photo; lines about the command line, the module and the root left out.) It agrees with Linux: 30 PCI functions, the clock, the disk's
size, the time (UTC), the panel's own resolution. The keyboard works, and `lantern &`, with the touchpad: windows made, moved, and left again. Every CPU ran, with
neither the erratum nor the MTRRs seen to, which says little about either.

The first prompt had the USB lines printed after it (the stick was found after rc had started), so Enter was needed to see another. Only how it looks.

Then, in the same image:

- **`torture smp` and `torture all`**: nothing `BAD`. By hand the case was no hotter than under Debian, idle. Two runs; nothing long.
- **A USB mouse** works in Lantern in either left port. In the right ports nothing happens, as expected with no EHCI or OHCI.
- **`exit`** ends the processes and leaves the machine on, as expected with no `_S5`: the power button is what turns it off.

Not tried: the network (no driver), anything long.

### 2: 2026-12-01, N10's drivers

N10's tree before it was committed (on `5cdec46`), `torch.iso` on the SanDisk stick in a left port, BIOS, `root=rom`. Up to rc on 4 CPUs again; the lines
new since run 1:

```
torch: mtrr 4 of 8 ranges, others type 0
torch: acpi: embedded controller at 0x62 0x66, gpe 22
torch: acpi: aml battery adapter lid backlight
torch: ohci0: 5 ports, intx
torch: ehci0: 5 ports, intx
torch: ohci1: 5 ports, intx
torch: ehci1: 5 ports, intx
torch: ether0: Realtek RTL8168E-VL, (its address)
torch: usb 2: 5986/02ac high, ehci1 port 1
```

- **The CPU**: no `division made safe`, so the firmware had set DE_CFG's bit itself. No MTRRs put right: every CPU's were the first's when Torch
  looked. Linux said they weren't; its count ("9 variable MTRRs") has TOP_MEM2 in it, so it doesn't see them as Torch does, and why it differed isn't known.
- **USB**: a mouse in the right ports works now. The camera (`5986/02ac`) is found on EHCI at high speed.
- **The network**: an address by DHCP (`netstat -i`), and `hget` fetched `google.com`.
- **`torture all`**: passes.
- **The backlight**: reads and writes work, and the panel follows. The first read said 10 with the panel at its brightest: `_BQC` says what the firmware
  has kept, not the panel, until a `_BCM`. The kernel now sets 100 at start.
- **Power**: `ac on`, `battery 100 full holds 13%` (Linux's survey: 7.4 Wh of 55.1 when new, 13%), `lid open`. Unplugged: `ac off`,
  `battery 100 discharging 1h00m holds 34%`. The 34% and the round hour aren't explained: `/dev/power` now has a `capacity` line with the firmware's numbers.
- **Notifications**: each change came as a `Notify` (`AC__`, `BAT0` 0x80 and 0x81, `LID_` 0x80, `PCI0` 0, `WMID` 0x80, HP's WMI), and uACPI said on the console
  that no one listened. A handler on the namespace's root takes them now.
- **Turning off**: the power button, `power off` and `exit` each turn it off, by S5 (tried again in run 3).

### 3: 2026-12-02, after run 2's fixes

The same, with the root's `Notify` handler, `_BCM` at start and the `capacity` line. The console says nothing when the adapter is plugged in or out
or the lid moves; `/dev/backlight` reads 100 after boot; the power button, `power off` and `exit` each turn it off. With the lid shut the keyboard
is ignored (the embedded controller's doing, as on most laptops): `sleep 10; power` and shutting it shows `lid closed`.

The `capacity` line explains run 2's battery: `design 55080 full 19386 now 19387 rate 0` (mWh), and later `full 19429 now 19430`,
plugged in or not. "Full" is the battery's gauge's own estimate, and it moves: Debian had it at 7398 (13%), and run 2 saw 13% until
`Notify(BAT0, 0x81)`, which says the information changed, then 34%. "Now" a little over "full" is shown as 100. The rate is 0 whether it's
charging or not, so no time is shown; run 2's `1h00m` was a moment when it equalled what was left. Torch says what the firmware says.

### 4: 2026-12-02, `inst`

N10's tree, `torch.iso` on one SanDisk Ultra (28 GB) and a second of the same model to install to, BIOS, `root=rom`.

- `inst` listed `sdC0` (the internal disk, `an MBR`: its table read, its one partition seen, nothing written), `sdU0` (the stick booted
  from, `an MBR`: the ISO's) and `sdU1`. `inst sdU1`, its name typed back: `esp` 256 MB, `hearth` 28 GB, `root=hearth:` a random UUID.
- Booted from that stick alone (Esc, F9): `cmdline root=hearth:...`, `hearth: main: #S/sdU0/hearth, 7441920 blocks`, nothing to
  replay; its `ctl` says `writable`, and a file written to `/lib` is there.
- Its plug pulled while it ran (after a write, and the 5 s commit); booted again, the file written before was there (`before`); then
  from the live stick, `hearthck /dev/sdU1/hearth`:
  nothing to say, so clean.
- The two sticks are the same model and size: only their names and partitions told them apart in `inst`'s list.
- `ipconfig` had no answer from the router this time (it waits for the owner to let a new machine on, from its app); earlier boots
  had an address. What it and the USB lines print after rc's prompt lands on the prompt's line: only how it looks.

With this the checklist of [bringup.md](../bringup.md), "Laptop milestone", is done (`pair` is N13's).

### 5: 2026-12-13, paired with a VM (N13)

`faf04df`'s `torch.img` on the SanDisk stick, BIOS, the live root (`root=rom`), on the wired network (192.168.1.132 by
DHCP). The VM: the same build in QEMU on the PC (192.168.1.196), user networking with the PC's TCP ports 17019 and
17020 forwarded to it (`hostfwd`), so the laptop reaches it at the PC's address and it reaches the laptop through
QEMU's NAT. On each: a name in `/dev/sysname`, `tinderbox` (which said it couldn't keep the key: the live root has no
`/adm/keys`, so the key and the pairing lasted as long as the boot), `listen -b tcp!*!torch seal -s`.

- **`pair`**: waiting on the laptop, `pair 192.168.1.132` on the VM. Both showed 979829; `yes` on each; `paired with
  vm` and `paired with laptop`.
- **The VM to the laptop**: `import -h 192.168.1.132 laptop /dev /tmp/l` read the laptop's `sysname` and `power`
  (`ac on`, its battery, `lid open`); `carry` ran `echo hello from $peer, at ...` (`hello from vm, at laptop`) and
  `cat /dev/backlight` there; `rc -c 'exit oops'` came back as status `oops`; an interactive `carry laptop`, where
  `sleep 100` was ended by ^C typed at the VM and the shell went on.
- **The laptop to the VM**: the same import (`vm`) and carry (`hello from laptop, at vm`) through the PC's forwarded
  port; an interactive `carry vm`, ^C typed at the laptop's keyboard ending a `sleep 100` there and leaving the
  shell, `exit` back to the laptop's.
- **Forgotten**: `pair -d laptop` on the VM; the laptop's next `import` said `import: vm: the call was refused`, and
  the VM's console `seal: handshake: not a paired machine`.

Windows' firewall (its Public profile blocks what comes in) let the laptop's calls to the forwarded port through.
Found on the VM's side: after `exit` from a carried shell in which ^C had been typed, the caller's `$status` said
`interrupt`; the caller's rc had the note too (the console posts to the group of whoever opened it last) and put
`interrupt` over carry's own status. Plan 9's rc doesn't; Torch's rc no longer does when a child ended to say.

### 6: audio (N13), recorded 2026-12-14

A build with `#A` and `play` (`drivers/hda.c`), reported by the owner after the run; the build, command line, date
and which output played weren't written down at the time. What the HD Audio cases do in QEMU and VirtualBox
(`audio_hda`, and the AC'97 and virtio-sound entries' cases) was done on the laptop's SB900 HDA, and all of it worked
as expected:

- `/dev/audioctl` read, and written back.
- `/dev/random` fed into `/dev/audio`.
- The volume read and set before playing and after, and changed while playing.

Nothing was seen that needed a GPIO-driven amplifier or a codec quirk. Following a headphone plug wasn't tried: the
output is still chosen at boot, or by `out`.

### 7: 2026-12-14, Ash's snapshots kept on the laptop (N13)

The laptop on the live root (`root=rom`), on the wired network (192.168.1.132), and a VM in QEMU on the PC calling
it through QEMU's NAT; the build wasn't written down. Both kept the sysname `torch`, so each knew the other as
`torch`. The VM's console was recorded; the laptop's was seen, not recorded. On each, `tinderbox` (the key for the
boot only, as in run 5).

- **`pair`**: `pair` waiting on the laptop, `pair 192.168.1.132` on the VM; 615392 on both, `yes`, `paired with
  torch`. A first try had called the pair service with only `listen -b tcp!*!torch seal -s` running on the
  laptop: `connection refused`, as it should be (`pair` answers port 17020, `seal` 17019).
- **The laptop's arena**, as `ash_remote`'s: `/tmp/adm/ash` naming `/tmp/adm/arena`, formatted, `bind /tmp/adm /adm`,
  then `listen -b tcp!*!torch seal -s` started again so that `seal` and `ash store` see it.
- **`ash snap -r torch -h 192.168.1.132 -t /tmp/home`** on the VM: `2026/1215: 1 file, 1 read, 3 new blocks`; after
  `echo two >>/tmp/home/notes`, `2026/1215.1`, 3 new blocks. The name is the VM's date in UTC, already the 15th. On the
  laptop `ash serve -s torch`: the first snapshot's `notes` said `one`, the second's `one` and `two`. `-r laptop`
  said `not a paired machine`: the peer's name is its sysname.
- **Refused**: the laptop forgetting the VM (`pair -d`): `ash: torch: the call was refused`, twice; paired again
  (367454), then `/adm` unmounted on the laptop: `ash: torch: no arena here: no /adm/ash`.

Not tried: the arena on the laptop's disk (booting `disk.img`), so that it and the pairing outlast the boot, and
`ash snap -r` nightly from the VM's `/adm/cron`.
