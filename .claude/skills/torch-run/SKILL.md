---
name: torch-run
description: Boot Torch in QEMU and see what it does. Use to run, start, launch or screenshot the OS, to check a change on the real boot path (serial log and framebuffer), or to try a kernel command line.
---

# Running Torch

Build first (`mingw32-make`). Everything goes through `tools/qemu.py`, which finds QEMU (`E:\qemu`, or `QEMU_DIR`).

## Headless: what an agent uses

```
python tools/qemu.py --headless --timeout 15
```

Boots `build/x86_64/torch.img` with no window, prints the whole serial log when QEMU ends or the timeout passes, and
exits with QEMU's status (124 at the timeout, which is normal for a kernel that boots and then idles).

| Want | Add |
|-|-|
| The screen | `--shot build/shot.png`, then Read the PNG. Taken at the timeout, so QEMU must still be running: don't combine with `test=...`, which ends the machine first |
| UEFI instead of BIOS | `--fw uefi` (allow 15 s more; OVMF is slow under emulation) |
| AArch64 (QEMU's virt, EDK2, Limine; build with `make ARCH=arm64`) | `--arch arm64` (UEFI only; semihosting ends it as isa-debug-exit would) |
| AArch64 as a Linux Image (QEMU's `-kernel`, root.tar the initrd, no firmware) | `--arch arm64 --linux`; `-- -machine virtualization=on` enters at EL2 |
| Another kernel command line | `--cmdline "root=rom debug=mem"` (builds `build/x86_64/run.img` with it) |
| A self-test | `--cmdline "root=rom test=null"`: runs that branch of `kerneltest()` and ends the machine (33 clean, 35 panic) |
| One CPU, less memory | `--smp 1 --mem 256M` (defaults: 4 CPUs, 1G) |
| Extra QEMU devices | after `--`, e.g. `-- -device qemu-xhci -device usb-kbd` |
| An interrupt/reset log | `--log-int`, then read `build/qemu.log` |
| The installed disk, root on Hearth | `--image build/x86_64/disk.img` (`mingw32-make run-disk` with a window). It is written to as a real disk is: delete it and `make` for a fresh one. Its command line is its own: `qemu.py` refuses `--cmdline` with `--image` |

Command-line words the kernel knows so far: `root=rom`, `test=NAME`, `init=PATH` (process 1 instead of
`/bin/init`), `debug=mem` (print the whole memory map),
`clock=tsc` or `clock=hpet` (which counter is the clock), `i8042=force` (look for a keyboard controller the
firmware denies).

With no `test=` the kernel runs `/bin/init`: the motd, then **rc** with a `% ` prompt on the screen and the serial
line (`ls /bin` for the commands; `exit` or Ctrl+D ends the machine). `cat /dev/consctl`, `read -m -n 6 /dev/kbd`
and `` m=`{read -m /dev/mouse} `` look at the console's settings, the keyboard and the pointer; `ns` prints the namespace (`/lib/namespace` makes it); `keys` shows raw
keys. `qemu.py --headless` can't type at it: to drive it, write a case (the `torch-build` skill) or a few lines
of Python around `tools/qemu.py`'s `Qemu` class (`send()` types on the serial line, `command("send-key", ...)`
presses keys, `screenshot()` saves the screen).

Serial output is the kernel's `print` to COM1. Lines starting `torch: ` are boot diagnostics; the framebuffer shows
the same text in the Spleen font.

## With a window: what a person uses

```
mingw32-make run            # BIOS; the serial line is the terminal
mingw32-make run-uefi
```

These block until the window is closed, so don't run them from an agent's foreground shell.

## What a good boot looks like (so far)

```
Torch x86_64
torch: boot limine bios
torch: cmdline root=rom
torch: memory 1023 MB in 19 ranges
torch: fb 1280x800 32bpp at 0xfd000000
torch: module /boot/root.tar 10240 bytes
torch: rsdp 0xf52e0
torch: cpus 4
torch: pages 259437 free of 262111, page array 8192 KB
torch: mmu 2 MB pages in the direct map
torch: lastlog 0 bytes from the boot before, kmesg at 0x100000
torch: acpi 0: 5 tables, 4 cpus, 1 ioapics, hpet 0xfed00000, ecam 0xb0000000, reset port
torch: apic 0 version 0x14
torch: ioapic at 0xfec00000, lines 0 to 23
torch: clock hpet, timed by the hpet: tsc 3398 MHz in a virtual machine, apic timer 62783620 Hz
torch: time 1794848841 from the real-time clock
torch: i8042: keyboard mouse
%
```

No output at all, or output that stops early, is a fault before or during boot: use the `torch-debug` skill.

## Other machines

**VirtualBox**: `mingw32-make vbox`, or `python tools/vbox.py --fw bios|efi --cmdline "..." --expect REGEX
--timeout N`. It boots without a window, prints the serial log, and leaves `build/vbox/bios.png` and `efi.png` to
Read. The kernel can't end the machine there, so the script waits for `torch: halted` or a panic's backtrace; a
kernel that prints neither runs to the timeout. `--type "echo hi" --type "{up}" --type exit` types lines at rc
(with `--cmdline root=rom`); `exit` prints `torch: init ended: ok` and `torch: halted`. VirtualBox's own log of the run is
`build/vbox/bios-vbox.log`. Everything VirtualBox keeps is under `build/vbox`. `--image build/x86_64/disk.img --type exit` boots
the installed disk instead (its own command line, `--cmdline` ignored, and no `test=`: without `--type exit` it runs
to the timeout; the image is left as it was).

The laptop and the phone are in `docs/build.md` and `docs/bringup.md`. `torch.img` (live, `root=rom`) and `disk.img` (GPT, root on Hearth) are raw disks that
boot by BIOS and UEFI; for a USB stick write it whole (Rufus "DD image" mode). Writing a stick destroys what's on it: that is
the owner's to do, not an agent's.
