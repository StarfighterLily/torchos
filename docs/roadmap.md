# Torch: roadmap

What gets built, in what order, and how each milestone is known to be done. The order follows the goal: Torch in
QEMU and VirtualBox first, then on the old laptop, then on the phone, with the system growing richer along the way.
Milestones are numbered N0 onwards ("N" for native) so they're never confused with Torch on Flare's M0–M12, several of
which they repeat on new ground.

Each milestone ends with its tests passing on the matrix in [build.md](build.md) (QEMU BIOS and UEFI; VirtualBox
from N5 on; AArch64 from N11 on), `torture` for what exists so far, the replay test, `make budget`, manual pages for
what's new, and an entry in `docs/log.md` saying what was done, what was found, and what moved (as `os.md` did for
Flare's milestones).

**Where things stand** is the table at the top of [log.md](log.md).

## Overview

| | Milestone | Runs on | Size of new code (estimate, lines) |
|-|-|-|-|
| N0 | Toolchain and "hello" | QEMU, VirtualBox | 1,500 |
| N1 | Memory and traps | QEMU, VirtualBox | 3,000 |
| N2 | Interrupts, time, keyboard, console | QEMU, VirtualBox | 3,000 |
| N3 | Processes, the first programs, rc | QEMU, VirtualBox | 9,000 |
| N4 | Namespaces, 9P, copy-on-write, commit, shared text | QEMU, VirtualBox | 8,000 |
| N5 | Disks and Hearth | QEMU, VirtualBox | 8,000 |
| N6 | Every CPU | QEMU, VirtualBox | 3,000 |
| N7 | The network | QEMU, VirtualBox | 10,000 |
| N8 | Lantern | QEMU, VirtualBox | 8,000 |
| N9 | USB | QEMU, VirtualBox | 7,000 |
| N10 | The old laptop | Laptop | 6,000 + uACPI |
| N11 | AArch64 | QEMU `virt` | 6,000 |
| N12 | The phone (deferred: no suitable phone yet) | Phone | device-specific |
| N13 | Pairing, Ash, audio, TLS | Everything | 9,000 + ports |
| N14 | Building Torch on Torch | Everything | 15,000 + ports |

## N0: Toolchain and "hello"

- The repository: `git init`, the layout in [build.md](build.md), the Makefile, clang and lld for x86-64.
- Limine in `third_party/`; `torch.iso` (BIOS and UEFI).
- A kernel that takes the Limine requests, fills `Bootinfo`, prints `Torch x86_64` and the memory map on COM1 and the
  framebuffer (a bitmap font), and exits QEMU through `isa-debug-exit`.
- `tools/torchrun.py` and the first case, `boot_hello`.

**Done when**: `make test` passes in QEMU (BIOS and UEFI), and VirtualBox (BIOS and EFI) shows the banner on the screen
and in its serial log.

## N1: Memory and traps

- GDT, TSS, IDT; every exception prints its registers and halts (later: becomes a note or a panic).
- The page allocator, `Page` array, the kernel's page tables, the direct map, the vmap region, the kernel heap.
- `print` and `kmesg`; `panic` with a backtrace through the appended symbol table (`mksyms`); UBSan in debug builds.
- `lastlog` (the previous boot's `kmesg` from preserved RAM).

**Done when**: cases deliberately fault (null pointer, a stack overflowing into its guard page, a UBSan report) and the
transcripts show the right message; a memory test allocates and frees everything in patterns and checks it.

## N2: Interrupts, time, keyboard, console

- ACPI static tables (MADT, HPET, MCFG, FADT); local APIC and IOAPIC; masking the 8259s.
- The tick, the calibrated TSC or HPET clock, the CMOS RTC; `nsec`.
- The i8042 driver (keyboard, PS/2 mouse); keymaps.
- The framebuffer console with UTF-8 and scrollback; the line discipline with editing and history ([graphics.md](graphics.md)).
- `#c` with `cons`, `consctl`, `kbd`, `time`, `kmesg`, `sysstat` (kernel-side only: no processes yet; a built-in
  kernel monitor reads lines and echoes them).

**Done when**: typed lines are echoed and edited with history on both VMs; the clock agrees with the host's; reboot works
through the FADT reset register.

## N3: Processes, the first programs, rc

What Torch on Flare's M2 and M3 did, on the new kernel:

- `Proc`, `Mach`, per-process kernel stacks, the context switch, the scheduler (one CPU), `sleep`/`wakeup` on `Rendez`,
  `waserror`, `kproc`s.
- User mode: segments (text, data, BSS, stack), faults, stack growth, `syscall` entry and `uret`.
- The calls: `open close pread pwrite seek stat fstat dup pipe chdir fd2path rfork exec exits await errstr sleep alarm
  nsec brk notify noted` (with copying `rfork` first; copy-on-write in N4).
- `#R` (the boot image), `#c`, `#|` (pipes), `#p` (`/proc`: `status ctl note notepg`), `#e`.
- Notes, note groups, `^C`, `kill`.
- `libc`, `libbio`; `init`, `rc` (Flare's rc first, then the additions in [userland.md](userland.md)), `echo cat ls wc
  pwd ps kill sleep date mkdir` (read-only root: `mkdir` fails cleanly), and Flare's test programs `calls`, `notes`,
  `fault`, `hello`, `count`.

**Done when**: Flare's `os_boot`, `os_calls`, `os_faults`, `os_rc`, `os_rc2`, `os_proc` and `os_notes` sessions, adapted
to the native commands, pass, and `torture` passes its process, fd, pipe and note sections.

## N4: Namespaces, 9P, copy-on-write, commit, shared text

- `Chan` walks with qids; the mount table; `bind`, `mount`, `unmount`, unions with the busy rule; `#s`; device masks and
  `nomount`; `ns`, `/proc/n/ns`.
- `#M`, the 9P client, with tags, many outstanding requests and `Tflush`; `wstat`; `lib9p`; `ramfs` (and `/tmp`), `mount`,
  `rm` (early, from N5, for `os_srv`); `rofs`;
  `sandbox`.
- Copy-on-write `rfork`; commit accounting ([kernel.md](kernel.md), "Commit"); `RFMEM`, shared segments, `#g`,
  `rendezvous`, semaphores; `libthread`.
- The image cache (shared text).
- The ctl grammar everywhere so far, and the replay test.

**Done when**: Flare's `os_ns`, `os_mount`, `os_srv` and `os_heap` sessions pass in their native form; `torture` fills
memory and every process still running survives; three shells running the same programs share text (seen in
`/proc/n/segment`); the replay test passes.

## N5: Disks and Hearth

- PCI enumeration (ECAM and legacy), MSI and MSI-X.
- virtio core and virtio-blk; AHCI.
- `#S`, GPT, write protection; the block cache.
- Hearth: the on-disk format, the journal, `#H`; `mkhearth` and `hearthck` on the host and on Torch (shared code).
- Root selection (`root=hearth:...`); `fatfs`, `mkfat`; `/n/boot`.
- File programs: `cp mv chmod touch cmp diff du df tar gzip walk test` (`rm` came with N4); `ed`.

**Done when**: Flare's `os_files`, `os_ed` and `os_tar` sessions pass on Hearth; the crash test passes 200 runs; `disk.img`
boots on VirtualBox's AHCI; Hearth's host tests pass with ASan.

## N6: Every CPU

- Starting the other CPUs; per-CPU `Mach`, run queues, page caches; IPIs and TLB shootdown; the big kernel lock (D8).
- Balancing; the minimum slice before wakeup preemption.
- `/dev/sysstat` per CPU.
- Then the first finer locks, guided by `#k/prof` and `biglock` wait counts.

**Done when**: Flare's `os_smp` session (`spin` on one CPU and on all, the sums agreeing; `cat /dev/random > /dev/null &`
with the shell still answering) passes at 1, 2, 4 and 8 CPUs; `torture all` passes at 4 CPUs 50 times in a row.

## N7: The network

- `#l` with virtio-net and e1000; `#I`: ARP, IPv4, ICMP, UDP, TCP, loopback ([network.md](network.md)).
- `ipconfig` (DHCP), `cs`, `dns`, `timesync`, `listen`, `dial`, `call`, `ping`, `netstat`, `hget` (HTTP only), `snoopy`.
- `import` and `export` unsealed for the host only (`devhost`, `u9srv.py`).
- `netlog`.

**Done when**: `tcptest` moves 100 MB each way with the host with fault injection on, checksums matching; `hget
http://...` fetches a page through QEMU's and VirtualBox's NAT; the host share works for the development loop.

## N8: Lantern

- `#v` (framebuffer as file and segment, Bochs/VirtualBox VGA mode setting, virtio-gpu), `#m` (PS/2 mouse, virtio
  tablet), the cursor.
- `libgfx`, fonts, PNG.
- Lantern: windows as file servers, text windows with editing and the snarf buffer, graphical windows through segments,
  the menu, keyboard shortcuts ([graphics.md](graphics.md)).
- `screenshot`, `img`, `clock`.

**Done when**: Flare's `os_wm` and `os_wm2` sessions in their native form pass (scripted through `/n/lantern` and
QEMU's mouse); every text program runs unchanged in a window; screenshots of a scripted session match the recorded ones;
the scrolling and dragging speed targets in [graphics.md](graphics.md) are met in QEMU with acceleration.

## N9: USB

- xHCI and `#u`; `usb/start`, `usb/kb`, `usb/mouse`, `usb/disk`, `usb/ether` (CDC-ECM/NCM).

**Done when**: in QEMU with `qemu-xhci`, a USB keyboard, tablet, disk and network adapter all work; VirtualBox's xHCI the
same; unplugging each mid-use fails its users cleanly.

## N10: The old laptop

[bringup.md](bringup.md) is the procedure. Drivers as the survey ([hw/laptop.md](hw/laptop.md)) shows the laptop needs:
RTL8169, EHCI and OHCI; and what else it found there. uACPI: power off, the power button, battery, AC, lid, backlight, `_PRT` routing. `inst`. `debug=early` and
`debug=step`.

**Done when**: the checklist in [bringup.md](bringup.md), "Laptop milestone", is complete.

## N11: AArch64

- `kernel/arm64/`: the Limine entry and the Linux Image entry, page tables, exception vectors, the GIC, the generic timer,
  PSCI, the device tree.
- PL011, PL031, virtio over PCI and MMIO, `ramfb`, simple-framebuffer.
- The whole userland built for AArch64.

**Done when**: every case passes on QEMU `virt` as on x86-64, at 1 and 4 CPUs; the Linux Image entry boots under QEMU's
`-kernel` with a device tree (rehearsing the phone's path).

## N12: The phone

[bringup.md](bringup.md), "The phone": steps 1 to 5 on any unlockable phone, then as far as the phone's documentation
allows.

**Done when**: as [bringup.md](bringup.md) says, with the log in `docs/hw/phone.md`.

**Deferred (2026-12-04) until there is agreeable hardware**: a phone whose boot loader unlocks and that can enter a
kernel in AArch64. None of the three on hand qualifies ([hw/phones.md](hw/phones.md)): the Alcatel 5041C and the LG
SP200 can't be unlocked, and the Alcatel's signed ATF enters everything above it in AArch32
([hw/alcatel-5041c.md](hw/alcatel-5041c.md)); the Samsung J3 Prime has no OEM unlock at all. Work goes on with N11's
remainder, N13 and N14 meanwhile; N13's and N14's "Everything" means the machines there are. What of the phone can be
rehearsed in QEMU's `virt` is done there: the Linux Image entry with a device tree (N11, steps 1 to 3 of
[bringup.md](bringup.md)'s), and `#m/touch` with Lantern's touch mode on QEMU's `virtio-multitouch`, so steps 8 and 9
on a phone need only its controller's driver.

## N13: Pairing, Ash, audio, TLS

- Tinderbox, `pair`, `seal`, sealed `import`/`export`, `carry` ([network.md](network.md)); Monocypher.
- Ash: the arena, the index, `ash snap`, `ash serve`, `yesterday`, `ash prune`, remote snapshots ([storage.md](storage.md)).
- `#A` with HDA, AC'97 and virtio-sound; `play`.
- TLS through BearSSL; `hget https://`.
- `cron`, `awk`, Lua, and the other ports in [userland.md](userland.md).

**Done when**: two VMs pair, import each other's `/dev`, and `carry` works; a month of simulated daily snapshots (the
clock stepped a day at a time through `/dev/time`) dedups as expected and `yesterday` finds every version; the laptop and a VM (and the phone if it got
that far) do all of this for real.

## N14: Building Torch on Torch

[userland.md](userland.md), "Ember and building Torch on Torch": cproc and QBE through `ape`, `as` and `ld` for Torch,
then `ec`, the native Ember compiler.

**Done when**: Torch's userland, rebuilt on Torch, matches the host's build byte for byte; then the kernel; then a new
program written in Ember on Torch, in Lantern, by hand.

## After that

First what the specification lists and the milestones left out ([the log](log.md)'s table, "Owed"): the text tools
(done, December 2026), rc's here documents, `<{}`, functions in `/env` and start-up file (done, December 2026), the
rest of [userland.md](userland.md)'s programs (`cal mtime slay time newns srv sysinfo cpuinfo`, `disk/part` and `disk/sd` done, December 2026), and a `make` that builds
Torch on Torch (done, December 2026; D21).

Candidates, in no order: IPv6; a mouse-driven editor; content-defined chunking in Ash; instant snapshots in Hearth; a
TLS server; RISC-V 64 in QEMU; Raspberry Pi 4; I²C-HID touchpads; tickless idle and CPU power states for battery life;
suspend to RAM; position-independent executables with randomised placement; a plumber (Plan 9's message router between
programs).
