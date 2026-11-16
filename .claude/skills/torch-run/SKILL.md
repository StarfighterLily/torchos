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
| Another kernel command line | `--cmdline "root=rom debug=mem"` (builds `build/x86_64/run.img` with it) |
| A self-test | `--cmdline "root=rom test=null"`: runs that branch of `kerneltest()` and ends the machine (33 clean, 35 panic) |
| One CPU, less memory | `--smp 1 --mem 256M` (defaults: 4 CPUs, 1G) |
| Extra QEMU devices | after `--`, e.g. `-- -device qemu-xhci -device usb-kbd` |
| An interrupt/reset log | `--log-int`, then read `build/qemu.log` |

Command-line words the kernel knows so far: `root=rom`, `test=NAME`, `debug=mem` (print the whole memory map).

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
torch: halted
```

No output at all, or output that stops early, is a fault before or during boot: use the `torch-debug` skill.

## Other machines

**VirtualBox**: `mingw32-make vbox`, or `python tools/vbox.py --fw bios|efi --cmdline "..." --expect REGEX
--timeout N`. It boots without a window, prints the serial log, and leaves `build/vbox/bios.png` and `efi.png` to
Read. The kernel can't end the machine there, so the script waits for `torch: halted` or a panic's backtrace; a
kernel that prints neither runs to the timeout. Everything VirtualBox keeps is under `build/vbox`.

The laptop and the phone are in `docs/build.md` and `docs/bringup.md`. `torch.img` is a raw disk that
boots by BIOS and UEFI; for a USB stick write it whole (Rufus "DD image" mode). Writing a stick destroys what's on it: that is
the owner's to do, not an agent's.
