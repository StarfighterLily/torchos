# Torch: the log

What was done, what was found, and what moved, milestone by milestone, newest last
([roadmap.md](roadmap.md) asks for an entry per milestone, as `os.md` kept one for Torch on Flare).

## Where things stand

| Milestone | State |
|-|-|
| N0 Toolchain and "hello" | Done in QEMU (BIOS and UEFI). **Owed**: the VirtualBox runs, and the ISO (see below) |
| N1 Memory and traps | Traps, `print`, `kmesg`, `panic` with a named backtrace: done. **Not started**: the page allocator, the kernel's own page tables, the heap, the vmap region and stack guard pages, UBSan, `lastlog` |
| N2 onwards | Not started |

## 2026-11-16: N0, and the first part of N1

### Done

- The repository layout of [build.md](build.md), the `Makefile` and `mk/x86_64.mk`, clang and lld for
  `x86_64-unknown-elf`.
- Limine 9.6.7 (binary release) and the Spleen fonts in `third_party/`.
- The kernel: Limine requests into `Bootinfo` (`x86_64/boot-limine.c`), the console fanning out to the 16550 and the
  framebuffer (Spleen 8×16, or 16×32 on wide screens, UTF-8), `kmesg`, `print`, the banner and boot diagnostics,
  leaving QEMU through `isa-debug-exit`.
- N1's first bullet: GDT, TSS (with separate stacks for the double fault and NMI), IDT with a stub per vector; every
  exception prints its registers and a backtrace with function names, and stops. The symbol table is made by
  `tools/mksyms.py` and linked into the kernel.
- Host tools, all Python: `mkimage.py` (the boot image), `mkroot.py`, `mkfont.py`, `mksyms.py`, `qemu.py` (run,
  serial capture, screenshots, debugger and interrupt-log modes), `torchrun.py` (the transcript tests), `budget.py`.
- Seven cases: `boot_hello`, `kernel_fmt`, `trap_break`, `trap_panic`, `trap_null`, `trap_divide`, `trap_illegal`,
  passing on QEMU with SeaBIOS and with OVMF.
- For development with Claude: `CLAUDE.md`, four skills and a reviewer agent under `.claude/`.

### Found

- **The host has no xorriso, mtools, GNU make or VirtualBox**, and no MSYS2. It has LLVM-MinGW (clang 22, lld,
  `mingw32-make`), Python 3.13 and QEMU 11.1 with EDK2 firmware. So:
  - `make` is `mingw32-make`, and Makefile recipes use no shell syntax, so they run the same under Git Bash,
    PowerShell and cmd.
  - The boot medium is **`torch.img`, a raw disk** (MBR, one FAT32 partition, Limine installed for BIOS and UEFI),
    written entirely by `tools/mkimage.py`: its own FAT32 writer, and what `limine bios-install` does to an MBR disk
    reimplemented from `limine.c`. No host binary from `third_party/` is run. It boots in QEMU both ways and can be
    written whole to a USB stick, which is what the ISO was for. `torch.iso` waits for xorriso or a reason.
  - VirtualBox's half of N0's "done when" can't be checked here until it's installed.
- **OVMF writes escape sequences on the serial line**, ending on the same line as the kernel's first output. The
  harness takes the transcript from the first `Torch ` wherever it is in a line.
- **Transcripts and diagnostics needed separating from the first test**: the memory map, framebuffer address and RSDP
  differ between BIOS and UEFI. Rule adopted: lines beginning `torch: ` are diagnostics, dropped from transcripts and
  checked by regular expression (`expect:` in a case) where they matter. Panics follow it: `panic: reason` is compared;
  registers and the backtrace are `torch: ` lines.
- A firmware's memory map is long (43 ranges under OVMF) and scrolled the banner off the screen: the full map prints
  only with `debug=mem`.
- QEMU on Windows: the serial line is a TCP socket QEMU connects to the harness (reliable from the first byte, and
  two-way for typing later); screenshots come from the monitor's `screendump` over QMP, converted from PPM to PNG.
  OVMF needs its variables flash; each run gets a fresh copy.
- This host's `gdb` is MinGW's and can't read ELF. `lldb` (in the LLVM install) attaches to QEMU's stub and works
  scripted (`lldb -b -o ...`).
- Limine with base revision 3 leaves address 0 unmapped, so nil dereferences fault from the first instruction.
- `-fno-optimize-sibling-calls` is needed with `-O2` for backtraces to show every caller.

### Moved (differences from the documents, now recorded in them)

- [build.md](build.md): the host as found, `torch.img` in place of `torch.iso`, `tools/qemu.py` in place of
  `mk/qemu.mk`, the test case header as implemented.
- `print` uses C's `printf` verbs (`%llu`, `%lx`), not Plan 9's (`%llud`, `%lux`), so the compiler's format checking
  works on every call. There is no `ulong`: sizes are spelled `u32`, `u64`.
- The symbol table is a last section of the kernel (two links) rather than a trailer appended to the file: the same
  idea, and it's there on every boot path without the loader's help.
- `archinit()` (traps) runs before memory setup, earlier than step 3 in [kernel.md](kernel.md)'s table, so that a
  fault during memory setup is reported instead of resetting the machine.

### Not yet tested

- `torchrun.py`'s typing of script lines at a `% ` prompt (nothing prints a prompt until N2's monitor or N3's rc).
- The framebuffer console at 24 and 16 bits per pixel, and the 16×32 font (QEMU gave 1280×800 at 32).
- The serial probe on a machine with no COM1.

### Next

N1's remainder, in this order: the page allocator over `Bootinfo`'s usable ranges and the `Page` array; the kernel's
own page tables (direct map of everything, the image with text read-only, the vmap region); the heap; a kernel stack
with a guard page and the overflow test; UBSan handlers; `lastlog`.
